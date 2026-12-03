/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#include "api/api_agent_history.h"

#include "apiwrap.h"
#include "base/weak_ptr.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "main/main_session.h"

#include <algorithm>
#include <memory>

namespace Api {
namespace {

std::optional<AgentBridge::CloudMediaRef> ExtractMediaRef(
		const MTPMessageMedia &media) {
	return media.match([](const MTPDmessageMediaPhoto &)
		-> std::optional<AgentBridge::CloudMediaRef> {
		return AgentBridge::CloudMediaRef{
			.kind = u"photo"_q,
			.downloadable = true,
		};
	}, [](const MTPDmessageMediaDocument &data)
		-> std::optional<AgentBridge::CloudMediaRef> {
		AgentBridge::CloudMediaRef ref;
		ref.kind = u"document"_q;
		ref.downloadable = true;
		if (const auto doc = data.vdocument()) {
			doc->match([&](const MTPDdocument &d) {
				ref.mimeType = qs(d.vmime_type());
				ref.size = d.vsize().v;
				for (const auto &attr : d.vattributes().v) {
					attr.match([&](const MTPDdocumentAttributeFilename &f) {
						ref.fileName = qs(f.vfile_name());
					}, [&](const MTPDdocumentAttributeVideo &) {
						ref.kind = u"video"_q;
					}, [&](const MTPDdocumentAttributeAudio &a) {
						if (a.is_voice()) {
							ref.kind = u"voice"_q;
						}
					}, [](const auto &) {});
				}
			}, [&](const MTPDdocumentEmpty &) {
				ref.downloadable = false;
			});
		} else {
			ref.downloadable = false;
		}
		return ref;
	}, [](const auto &) -> std::optional<AgentBridge::CloudMediaRef> {
		return AgentBridge::CloudMediaRef{
			.kind = u"unsupported"_q,
			.downloadable = false,
		};
	});
}

void PopulateFromInfo(
		not_null<Data::Session*> owner,
		PeerId fromPeerId,
		AgentBridge::CloudMessage &out) {
	if (!fromPeerId) {
		return;
	}
	out.fromId = QString::number(fromPeerId.value);
	if (const auto fromPeer = owner->peerLoaded(fromPeerId)) {
		out.fromName = fromPeer->name();
		out.fromUsername = fromPeer->username();
	}
}

std::vector<AgentBridge::CloudMessage> ExtractMessages(
		not_null<Data::Session*> owner,
		const QString &chatIdStr,
		const QVector<MTPMessage> &messages) {
	std::vector<AgentBridge::CloudMessage> result;
	result.reserve(messages.size());

	for (const auto &tlMsg : messages) {
		tlMsg.match([&](const MTPDmessage &data) {
			AgentBridge::CloudMessage msg;
			msg.id = data.vid().v;
			msg.date = data.vdate().v;
			msg.out = data.is_out();
			msg.text = qs(data.vmessage());
			msg.chatId = chatIdStr;

			if (const auto from = data.vfrom_id()) {
				PopulateFromInfo(owner, peerFromMTP(*from), msg);
			}
			if (const auto reply = data.vreply_to()) {
				reply->match([&](const MTPDmessageReplyHeader &r) {
					msg.replyToId = r.vreply_to_msg_id().value_or_empty();
					if (r.is_forum_topic()) {
						msg.topicId = r.vreply_to_top_id().value_or(msg.replyToId);
					} else if (const auto top = r.vreply_to_top_id()) {
						msg.topicId = top->v;
					}
				}, [](const auto &) {});
			}
			if (const auto media = data.vmedia()) {
				msg.hasMedia = true;
				msg.media = ExtractMediaRef(*media);
			}
			result.push_back(std::move(msg));
		}, [&](const MTPDmessageService &data) {
			AgentBridge::CloudMessage msg;
			msg.id = data.vid().v;
			msg.date = data.vdate().v;
			msg.out = data.is_out();
			msg.service = true;
			msg.chatId = chatIdStr;
			if (const auto from = data.vfrom_id()) {
				PopulateFromInfo(owner, peerFromMTP(*from), msg);
			}
			if (const auto reply = data.vreply_to()) {
				reply->match([&](const MTPDmessageReplyHeader &r) {
					msg.replyToId = r.vreply_to_msg_id().value_or_empty();
					if (r.is_forum_topic()) {
						msg.topicId = r.vreply_to_top_id().value_or(msg.replyToId);
					} else if (const auto top = r.vreply_to_top_id()) {
						msg.topicId = top->v;
					}
				}, [](const auto &) {});
			}
			result.push_back(std::move(msg));
		}, [&](const MTPDmessageEmpty &data) {
			AgentBridge::CloudMessage msg;
			msg.id = data.vid().v;
			msg.empty = true;
			msg.chatId = chatIdStr;
			result.push_back(std::move(msg));
		});
	}
	return result;
}

AgentHistoryResult ParseMessagesResponse(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		const MTPmessages_Messages &response) {
	auto &owner = session->data();
	const auto chatIdStr = QString::number(peer->id.value);

	AgentHistoryResult out;
	out.ok = true;
	if (const auto from = peer->migrateFrom()) {
		out.relatedChatId = QString::number(from->id.value);
	} else if (const auto to = peer->migrateTo()) {
		out.relatedChatId = QString::number(to->id.value);
	}

	response.match([&](const MTPDmessages_messages &data) {
		owner.processUsers(data.vusers());
		owner.processChats(data.vchats());
		out.messages = ExtractMessages(&owner, chatIdStr, data.vmessages().v);
	}, [&](const MTPDmessages_messagesSlice &data) {
		owner.processUsers(data.vusers());
		owner.processChats(data.vchats());
		out.messages = ExtractMessages(&owner, chatIdStr, data.vmessages().v);
	}, [&](const MTPDmessages_channelMessages &data) {
		owner.processUsers(data.vusers());
		owner.processChats(data.vchats());
		out.messages = ExtractMessages(&owner, chatIdStr, data.vmessages().v);
	}, [&](const MTPDmessages_messagesNotModified &) {
		out.messages.clear();
	});

	return out;
}

AgentHistoryResult MapMtpError(const MTP::Error &error) {
	AgentHistoryResult res;
	const auto &type = error.type();
	if (type == u"SEARCH_QUERY_EMPTY"_q) {
		res.ok = true;
		return res;
	}
	if (type.startsWith(u"FLOOD_WAIT_"_q)) {
		res.errorCode = u"flood_wait"_q;
		res.errorMessage = u"Telegram rate limit hit"_q;
		res.retryAfterSeconds = std::max(1, type.mid(11).toInt());
		return res;
	}
	if (type == u"PEER_ID_INVALID"_q
		|| type == u"CHANNEL_PRIVATE"_q
		|| type == u"CHANNEL_INVALID"_q
		|| type == u"USER_INVALID"_q
		|| type == u"CHAT_ID_INVALID"_q) {
		res.errorCode = u"peer_unavailable"_q;
		res.errorMessage = u"Peer is unavailable"_q;
		return res;
	}
	res.errorCode = u"rpc_error"_q;
	res.errorMessage = u"Telegram RPC error: "_q + type;
	return res;
}

} // namespace

Fn<void()> AgentHistory::FetchHistory(
		not_null<Main::Session*> session,
		PeerId peerId,
		qint64 offsetId,
		int limit,
		Fn<void(AgentHistoryResult)> done) {
	const auto peer = session->data().peerLoaded(peerId);
	if (!peer || peer->input().type() == mtpc_inputPeerEmpty) {
		done(AgentHistoryResult{
			.ok = false,
			.errorCode = u"peer_unavailable"_q,
			.errorMessage = u"Peer is unavailable"_q,
		});
		return {};
	}

	const auto clampedLimit = std::clamp(limit, 1, 100);
	const auto boundedOffset = static_cast<int32>(
		std::clamp<qint64>(offsetId, 0, std::numeric_limits<int32>::max()));
	const auto weakSession = base::make_weak(session.get());
	const auto cancelled = std::make_shared<bool>(false);

	const auto reqId = session->api().request(MTPmessages_GetHistory(
		peer->input(),
		MTP_int(boundedOffset),
		MTP_int(0),
		MTP_int(0),
		MTP_int(clampedLimit),
		MTP_int(0),
		MTP_int(0),
		MTP_long(0)
	)).done([=](const MTPmessages_Messages &result) {
		if (*cancelled || !weakSession) {
			return;
		}
		const auto resolvedPeer = weakSession->data().peerLoaded(peerId);
		if (!resolvedPeer) {
			done(AgentHistoryResult{
				.ok = false,
				.errorCode = u"peer_unavailable"_q,
				.errorMessage = u"Peer is unavailable"_q,
			});
			return;
		}
		done(ParseMessagesResponse(weakSession.get(), resolvedPeer, result));
	}).fail([=](const MTP::Error &error) {
		if (*cancelled || !weakSession) {
			return;
		}
		done(MapMtpError(error));
	}).send();

	return [=] {
		*cancelled = true;
		if (weakSession) {
			weakSession->api().request(reqId).cancel();
		}
	};
}

Fn<void()> AgentHistory::SearchMessages(
		not_null<Main::Session*> session,
		PeerId peerId,
		const QString &query,
		qint64 offsetId,
		int limit,
		Fn<void(AgentHistoryResult)> done) {
	const auto peer = session->data().peerLoaded(peerId);
	if (!peer || peer->input().type() == mtpc_inputPeerEmpty) {
		done(AgentHistoryResult{
			.ok = false,
			.errorCode = u"peer_unavailable"_q,
			.errorMessage = u"Peer is unavailable"_q,
		});
		return {};
	}

	const auto clampedLimit = std::clamp(limit, 1, 100);
	const auto boundedOffset = static_cast<int32>(
		std::clamp<qint64>(offsetId, 0, std::numeric_limits<int32>::max()));
	const auto weakSession = base::make_weak(session.get());
	const auto cancelled = std::make_shared<bool>(false);

	const auto reqId = session->api().request(MTPmessages_Search(
		MTP_flags(MTPmessages_Search::Flag()),
		peer->input(),
		MTP_string(query),
		MTP_inputPeerEmpty(),
		MTP_inputPeerEmpty(),
		MTP_vector<MTPReaction>(),
		MTP_int(0),
		MTP_inputMessagesFilterEmpty(),
		MTP_int(0),
		MTP_int(0),
		MTP_int(boundedOffset),
		MTP_int(0),
		MTP_int(clampedLimit),
		MTP_int(0),
		MTP_int(0),
		MTP_long(0)
	)).done([=](const MTPmessages_Messages &result) {
		if (*cancelled || !weakSession) {
			return;
		}
		const auto resolvedPeer = weakSession->data().peerLoaded(peerId);
		if (!resolvedPeer) {
			done(AgentHistoryResult{
				.ok = false,
				.errorCode = u"peer_unavailable"_q,
				.errorMessage = u"Peer is unavailable"_q,
			});
			return;
		}
		done(ParseMessagesResponse(weakSession.get(), resolvedPeer, result));
	}).fail([=](const MTP::Error &error) {
		if (*cancelled || !weakSession) {
			return;
		}
		done(MapMtpError(error));
	}).send();

	return [=] {
		*cancelled = true;
		if (weakSession) {
			weakSession->api().request(reqId).cancel();
		}
	};
}

} // namespace Api
