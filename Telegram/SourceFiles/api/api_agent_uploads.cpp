/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#include "api/api_agent_uploads.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/random.h"
#include "base/weak_ptr.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "storage/file_upload.h"
#include "storage/localimageloader.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "styles/style_chat.h"

#include <memory>
#include <optional>

namespace Api {
namespace {

struct UploadState {
	base::weak_ptr<Main::Session> weakSession;
	uint64 taskId = 0;
	std::optional<FullMsgId> localId;
	rpl::lifetime lifetime;
	Fn<void(AgentUploadOutcome)> done;
	bool finished = false;
	bool cancelled = false;
};

void FinishUpload(
		const std::shared_ptr<UploadState> &state,
		AgentUploadOutcome outcome) {
	if (state->finished) {
		return;
	}
	state->finished = true;
	state->lifetime.destroy();
	if (state->done && !state->cancelled) {
		auto cb = std::move(state->done);
		state->done = nullptr;
		cb(std::move(outcome));
	}
}

} // namespace

Fn<void()> AgentUploads::SendStagedFile(
		not_null<Main::Session*> session,
		PeerId peerId,
		const QString &stagedPath,
		const QString &kind,
		const QString &caption,
		qint64 replyTo,
		Fn<void(AgentUploadOutcome)> done) {
	const auto peer = session->data().peerLoaded(peerId);
	if (!peer || peer->input().type() == mtpc_inputPeerEmpty) {
		done(AgentUploadOutcome{
			.ok = false,
			.errorCode = u"peer_unavailable"_q,
			.errorMessage = u"Peer is unavailable"_q,
		});
		return {};
	}

	auto list = Storage::PrepareMediaList(
		QStringList{ stagedPath },
		st::sendMediaPreviewSize,
		session->premium());
	if (list.error == Ui::PreparedList::Error::TooLargeFile) {
		done(AgentUploadOutcome{
			.ok = false,
			.errorCode = u"file_too_large"_q,
			.errorMessage = u"File exceeds Telegram preparation size limit"_q,
		});
		return {};
	}
	if (list.error != Ui::PreparedList::Error::None || list.files.empty()) {
		done(AgentUploadOutcome{
			.ok = false,
			.errorCode = u"unsupported_media"_q,
			.errorMessage = u"File could not be prepared for sending"_q,
		});
		return {};
	}

	if (kind == u"photo"_q
		&& list.files.front().type != Ui::PreparedFile::Type::Photo) {
		done(AgentUploadOutcome{
			.ok = false,
			.errorCode = u"unsupported_media"_q,
			.errorMessage = u"File is not a supported photo for kind='photo'"_q,
		});
		return {};
	}

	list.files.front().caption = { caption, {} };

	const auto history = session->data().history(peer);
	SendAction action(history);
	action.clearDraft = false;
	if (replyTo > 0) {
		action.replyTo.messageId = FullMsgId(peer->id, MsgId(replyTo));
	}

	auto taskId = base::RandomValue<uint64>();
	while (taskId == 0) {
		taskId = base::RandomValue<uint64>();
	}

	auto state = std::make_shared<UploadState>();
	state->weakSession = base::make_weak(session.get());
	state->taskId = taskId;
	state->done = std::move(done);

	session->api().fileSendBound(
	) | rpl::filter([taskId](const ApiWrap::FileSendBound &ev) {
		return ev.taskId == taskId;
	}) | rpl::on_next([state](const ApiWrap::FileSendBound &ev) {
		state->localId = ev.localId;
	}, state->lifetime);

	session->data().itemIdChanged(
	) | rpl::on_next([state](const Data::Session::IdChange &change) {
		if (!state->localId
			|| change.oldId != state->localId->msg
			|| change.newId.peer != state->localId->peer
			|| !IsServerMsgId(change.newId.msg)) {
			return;
		}
		FinishUpload(state, {
			.ok = true,
			.serverMessageId = qint64(change.newId.msg.bare),
		});
	}, state->lifetime);

	session->api().fileSendFailed(
	) | rpl::on_next([state](const ApiWrap::FileSendFailed &ev) {
		if (!state->localId || ev.localId != *state->localId) {
			return;
		}
		FinishUpload(state, {
			.ok = false,
			.errorCode = u"send_failed"_q,
			.errorMessage = u"Telegram rejected media send: "_q + ev.error,
		});
	}, state->lifetime);

	const auto onUploadFailed = [state](FullMsgId itemId) {
		if (!state->localId || itemId != *state->localId) {
			return;
		}
		FinishUpload(state, {
			.ok = false,
			.errorCode = u"upload_failed"_q,
			.errorMessage = u"File upload failed"_q,
		});
	};
	session->uploader().documentFailed(
	) | rpl::on_next(onUploadFailed, state->lifetime);
	session->uploader().photoFailed(
	) | rpl::on_next(onUploadFailed, state->lifetime);

	session->data().itemRemoved(
	) | rpl::on_next([state](not_null<const HistoryItem*> item) {
		if (!state->localId || item->fullId() != *state->localId) {
			return;
		}
		FinishUpload(state, {
			.ok = false,
			.errorCode = u"send_cancelled"_q,
			.errorMessage = u"Outgoing message was removed before server confirmation"_q,
		});
	}, state->lifetime);

	const auto sendType = (kind == u"photo"_q)
		? SendMediaType::Photo
		: SendMediaType::File;
	session->api().sendFiles(
		std::move(list),
		sendType,
		nullptr,
		std::move(action),
		taskId);

	return [state] {
		state->cancelled = true;
		state->lifetime.destroy();
	};
}

} // namespace Api
