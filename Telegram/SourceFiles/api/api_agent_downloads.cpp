/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#include "api/api_agent_downloads.h"

#include "agent_bridge/agent_files.h"
#include "apiwrap.h"
#include "base/weak_ptr.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "storage/storage_agent_files.h"

#include <QtCore/QFileInfo>
#include <QtGui/QImage>
#include <algorithm>
#include <memory>

namespace Api {
namespace {

struct DownloadState {
	base::weak_ptr<Main::Session> weakSession;
	PeerId peerId;
	qint64 messageId = 0;
	QString mediaKind;
	QString partPath;
	Fn<void(qint64, qint64)> onProgress;
	Fn<void(AgentDownloadOutcome)> done;
	rpl::lifetime lifetime;
	mtpRequestId mtpReqId = 0;
	DocumentData *document = nullptr;
	bool cancelled = false;
	bool finished = false;
};

void FinishDownload(
		const std::shared_ptr<DownloadState> &state,
		AgentDownloadOutcome outcome) {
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

void StartMediaDownload(
		const std::shared_ptr<DownloadState> &state,
		not_null<HistoryItem*> item) {
	if (state->cancelled || !state->weakSession) {
		return;
	}

	const auto media = item->media();
	const auto isDocKind = (state->mediaKind == u"document"_q);
	const auto isPhotoKind = (state->mediaKind == u"photo"_q);

	auto *document = (media && isDocKind) ? media->document() : nullptr;
	auto *photo = (media && isPhotoKind) ? media->photo() : nullptr;

	AgentBridge::DownloadMediaCheck checkInfo;
	checkInfo.exists = true;
	checkInfo.protectedContent = item->forbidsSaving()
		|| item->isMediaSensitive()
		|| (document && document->forbidsFileSave());
	checkInfo.viewOnce = (media && media->ttlSeconds() > 0);
	if (isDocKind) {
		checkInfo.mediaMatchesKind = (document && !document->isNull());
		if (document) {
			checkInfo.expectedSize = document->size;
		}
	} else if (isPhotoKind) {
		checkInfo.mediaMatchesKind = (photo && !photo->isNull());
		if (photo) {
			checkInfo.expectedSize = photo->imageByteSize(Data::PhotoSize::Large);
		}
	}

	const auto valid = AgentBridge::ValidateDownloadMedia(checkInfo);
	if (!valid) {
		FinishDownload(state, {
			.ok = false,
			.errorCode = valid.error().code,
			.errorMessage = valid.error().message,
		});
		return;
	}

	const auto session = state->weakSession.get();

	if (document) {
		state->document = document;
		const auto expectedSize = document->size;
		const auto fileName = document->filename().isEmpty()
			? u"document.bin"_q
			: document->filename();
		const auto mimeType = document->mimeString().isEmpty()
			? u"application/octet-stream"_q
			: document->mimeString();

		const auto checkDocReady = [=] {
			if (state->cancelled || state->finished) {
				return;
			}
			if (state->onProgress) {
				state->onProgress(document->loadOffset(), expectedSize);
			}
			if (document->loading()) {
				return;
			}
			if (document->cancelled()) {
				FinishDownload(state, {
					.ok = false,
					.errorCode = u"download_failed"_q,
					.errorMessage = u"Document download was cancelled"_q,
				});
				return;
			}
			const QFileInfo partInfo(state->partPath);
			if (!partInfo.exists()
				|| partInfo.size() <= 0
				|| (expectedSize > 0 && partInfo.size() != expectedSize)) {
				FinishDownload(state, {
					.ok = false,
					.errorCode = u"download_incomplete"_q,
					.errorMessage = u"Document download did not write complete bytes"_q,
				});
				return;
			}
			FinishDownload(state, {
				.ok = true,
				.fileName = fileName,
				.mimeType = mimeType,
				.expectedSize = expectedSize,
			});
		};

		session->downloaderTaskFinished(
		) | rpl::on_next([=] {
			checkDocReady();
		}, state->lifetime);

		document->save(
			item->fullId(),
			state->partPath,
			LoadFromCloudOrLocal,
			false);
		checkDocReady();
		return;
	}

	if (photo) {
		const auto photoMedia = photo->createMediaView();
		const auto fileName = u"photo_"_q + QString::number(item->id.bare) + u".jpg"_q;
		const auto mimeType = u"image/jpeg"_q;

		const auto checkPhotoReady = [=] {
			if (state->cancelled || state->finished) {
				return;
			}
			if (photo->failed(Data::PhotoSize::Large)) {
				FinishDownload(state, {
					.ok = false,
					.errorCode = u"download_failed"_q,
					.errorMessage = u"Photo download failed"_q,
				});
				return;
			}
			if (!photoMedia->loaded()) {
				return;
			}
			const auto imagePtr = photoMedia->image(Data::PhotoSize::Large);
			if (!imagePtr) {
				FinishDownload(state, {
					.ok = false,
					.errorCode = u"download_failed"_q,
					.errorMessage = u"Loaded photo image is unavailable"_q,
				});
				return;
			}
			if (!imagePtr->original().save(state->partPath, "JPEG", 95)) {
				FinishDownload(state, {
					.ok = false,
					.errorCode = u"io_error"_q,
					.errorMessage = u"Failed writing photo to staging"_q,
				});
				return;
			}
			const auto writtenSize = QFileInfo(state->partPath).size();
			if (state->onProgress) {
				state->onProgress(writtenSize, writtenSize);
			}
			FinishDownload(state, {
				.ok = true,
				.fileName = fileName,
				.mimeType = mimeType,
				.expectedSize = writtenSize,
			});
		};

		session->downloaderTaskFinished(
		) | rpl::on_next([=] {
			checkPhotoReady();
		}, state->lifetime);

		photo->load(
			Data::PhotoSize::Large,
			item->fullId(),
			LoadFromCloudOrLocal,
			false);
		checkPhotoReady();
	}
}

void ResolveMessageAndDownload(const std::shared_ptr<DownloadState> &state) {
	if (state->cancelled || !state->weakSession) {
		return;
	}
	const auto session = state->weakSession.get();
	if (const auto item = session->data().message(
			state->peerId,
			MsgId(state->messageId))) {
		StartMediaDownload(state, item);
		return;
	}

	const auto peer = session->data().peerLoaded(state->peerId);
	if (!peer || peer->input().type() == mtpc_inputPeerEmpty) {
		FinishDownload(state, {
			.ok = false,
			.errorCode = u"peer_unavailable"_q,
			.errorMessage = u"Peer is unavailable"_q,
		});
		return;
	}

	const auto inputIds = QVector<MTPInputMessage>(
		1,
		MTP_inputMessageID(MTP_int(static_cast<int32>(state->messageId))));

	auto onMessages = [=](const MTPmessages_Messages &result) {
		if (state->cancelled || !state->weakSession) {
			return;
		}
		auto &owner = state->weakSession->data();
		auto applyList = [&](
				const QVector<MTPUser> &users,
				const QVector<MTPChat> &chats,
				const QVector<MTPMessage> &msgs) {
			owner.processUsers(users);
			owner.processChats(chats);
			for (const auto &msg : msgs) {
				owner.addNewMessage(
					msg,
					MessageFlags(),
					NewMessageType::Existing);
			}
		};
		result.match([&](const MTPDmessages_messages &d) {
			applyList(d.vusers().v, d.vchats().v, d.vmessages().v);
		}, [&](const MTPDmessages_messagesSlice &d) {
			applyList(d.vusers().v, d.vchats().v, d.vmessages().v);
		}, [&](const MTPDmessages_channelMessages &d) {
			applyList(d.vusers().v, d.vchats().v, d.vmessages().v);
		}, [](const MTPDmessages_messagesNotModified &) {});

		const auto item = owner.message(state->peerId, MsgId(state->messageId));
		if (!item) {
			FinishDownload(state, {
				.ok = false,
				.errorCode = u"not_found"_q,
				.errorMessage = u"Message not found"_q,
			});
			return;
		}
		StartMediaDownload(state, item);
	};

	auto onError = [=](const MTP::Error &error) {
		if (state->cancelled || !state->weakSession) {
			return;
		}
		const auto &type = error.type();
		if (type.startsWith(u"FLOOD_WAIT_"_q)) {
			FinishDownload(state, {
				.ok = false,
				.errorCode = u"flood_wait"_q,
				.errorMessage = u"Telegram rate limit hit"_q,
				.retryAfterSeconds = std::max(1, type.mid(11).toInt()),
			});
			return;
		}
		FinishDownload(state, {
			.ok = false,
			.errorCode = u"not_found"_q,
			.errorMessage = u"Message not found"_q,
		});
	};

	if (const auto channel = peer->asChannel()) {
		state->mtpReqId = session->api().request(MTPchannels_GetMessages(
			channel->inputChannel(),
			MTP_vector<MTPInputMessage>(inputIds)
		)).done(std::move(onMessages)).fail(std::move(onError)).send();
	} else {
		state->mtpReqId = session->api().request(MTPmessages_GetMessages(
			MTP_vector<MTPInputMessage>(inputIds)
		)).done(std::move(onMessages)).fail(std::move(onError)).send();
	}
}

} // namespace

Fn<void()> AgentDownloads::DownloadAttachment(
		not_null<Main::Session*> session,
		PeerId peerId,
		qint64 messageId,
		const QString &mediaKind,
		const QString &partPath,
		Fn<void(qint64 processed, qint64 total)> onProgress,
		Fn<void(AgentDownloadOutcome)> done) {
	auto state = std::make_shared<DownloadState>();
	state->weakSession = base::make_weak(session.get());
	state->peerId = peerId;
	state->messageId = messageId;
	state->mediaKind = mediaKind;
	state->partPath = partPath;
	state->onProgress = std::move(onProgress);
	state->done = std::move(done);

	ResolveMessageAndDownload(state);

	return [state] {
		state->cancelled = true;
		state->lifetime.destroy();
		if (state->mtpReqId && state->weakSession) {
			state->weakSession->api().request(state->mtpReqId).cancel();
		}
		if (state->document) {
			state->document->cancel();
		}
	};
}

} // namespace Api
