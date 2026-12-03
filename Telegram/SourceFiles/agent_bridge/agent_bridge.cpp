/*
This file is part of WickedGram Desktop,
an open-source fork of Telegram Desktop.
*/
#include "agent_bridge/agent_bridge.h"

#include "api/api_agent_downloads.h"
#include "api/api_agent_history.h"
#include "api/api_agent_uploads.h"
#include "core/application.h"
#include "settings.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "main/main_account.h"
#include "data/data_session.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_histories.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "apiwrap.h"
#include "api/api_common.h"
#include "api/api_send_progress.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_row.h"
#include "window/window_session_controller.h"
#include "window/window_controller.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <algorithm>
#include <memory>

namespace Agent {
namespace {

HttpResponse OperationLookupErrorResponse(
		AgentBridge::OperationLookupError error) {
	switch (error) {
	case AgentBridge::OperationLookupError::AccountInactive:
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Bound account is not active"_q);
	case AgentBridge::OperationLookupError::ProfileDisabled:
		return HttpResponse::Error(
			403,
			u"profile_disabled"_q,
			u"Profile is disabled"_q);
	case AgentBridge::OperationLookupError::PermissionDenied:
		return HttpResponse::Error(
			403,
			u"permission_denied"_q,
			u"Permission denied for operation"_q);
	case AgentBridge::OperationLookupError::NotFound:
	default:
		return HttpResponse::Error(
			404,
			u"not_found"_q,
			u"Operation not found"_q);
	}
}

QJsonObject ItemToJson(not_null<HistoryItem*> item) {
	QJsonObject obj;
	obj[u"id"_q] = qint64(item->id.bare);
	obj[u"date"_q] = qint64(item->date());
	obj[u"out"_q] = item->out();
	obj[u"text"_q] = item->originalText().text;
	obj[u"unread"_q] = item->unread(item->history());

	if (const auto from = item->from()) {
		obj[u"from_id"_q] = QString::number(from->id.value);
		obj[u"from_name"_q] = from->name();
		if (const auto user = from->asUser()) {
			obj[u"from_username"_q] = user->username();
		}
	}
	if (const auto peer = item->history()->peer) {
		obj[u"chat_id"_q] = QString::number(peer->id.value);
		obj[u"chat_title"_q] = peer->name();
	}
	if (const auto replyTo = item->replyToId(); replyTo.bare != 0) {
		obj[u"reply_to_id"_q] = qint64(replyTo.bare);
	}
	obj[u"has_media"_q] = (item->media() != nullptr);
	return obj;
}

QJsonObject PeerToJson(not_null<PeerData*> peer, History *history) {
	QJsonObject obj;
	obj[u"id"_q] = QString::number(peer->id.value);
	obj[u"title"_q] = peer->name();
	obj[u"username"_q] = peer->username();
	if (peer->isUser()) {
		obj[u"type"_q] = u"user"_q;
		if (const auto user = peer->asUser()) {
			obj[u"first_name"_q] = user->firstName;
			obj[u"last_name"_q] = user->lastName;
			obj[u"is_bot"_q] = user->isBot();
		}
	} else if (peer->isChannel()) {
		obj[u"type"_q] = (peer->asChannel() && peer->asChannel()->isBroadcast())
			? u"channel"_q
			: u"supergroup"_q;
	} else if (peer->isChat()) {
		obj[u"type"_q] = u"group"_q;
	} else {
		obj[u"type"_q] = u"chat"_q;
	}

	if (history) {
		obj[u"unread_count"_q] = history->unreadCount();
		if (const auto last = history->lastMessage()) {
			QJsonObject lastObj;
			lastObj[u"id"_q] = qint64(last->id.bare);
			lastObj[u"date"_q] = qint64(last->date());
			lastObj[u"text"_q] = last->originalText().text;
			lastObj[u"out"_q] = last->out();
			if (const auto from = last->from()) {
				lastObj[u"from_name"_q] = from->name();
			}
			obj[u"last_message"_q] = lastObj;
		}
	}
	return obj;
}

} // namespace

void Bridge::Start() {
	Instance().updateServerState();
}

void Bridge::Finish() {
	if (Instance()._server) {
		Instance()._server->stop();
	}
}

Bridge &Bridge::Instance() {
	static Bridge instance;
	return instance;
}

Bridge::Bridge() {
	const auto configPath = cWorkingDir() + u"tdata/wickedgram_agent.json"_q;
	Settings::SetDefaultConfigPath(configPath);
	if (GlobalSettings().configPath() != configPath) {
		GlobalSettings().setConfigPath(configPath);
	}
	_fileStaging.setBaseDir(cWorkingDir() + u"tdata/wickedgram_agent/staging"_q);
	_fileStaging.cleanupOnStartup();
	_journal.setFilePath(cWorkingDir() + u"tdata/wickedgram_agent/operations.json"_q);
	_journal.load();

	_server = std::make_unique<Server>(
		[=](const HttpRequest &req) {
			return handleRequest(req);
		},
		[=](const QString &tokenHash) {
			return GlobalSettings().policy().resolvePrincipal(
				tokenHash,
				activeAccountId());
		});

	// Listen to active session changes across domain
	Core::App().domain().activeSessionValue(
	) | rpl::on_next([=](Main::Session *session) {
		setSession(session);
	}, _lifetime);

	// Listen to setting and policy changes
	GlobalSettings().updates(
	) | rpl::on_next([=] {
		updateServerState();
	}, _lifetime);

	_operationSweepTimer.setInterval(1000);
	QObject::connect(&_operationSweepTimer, &QTimer::timeout, [=] {
		_operations.checkTimeouts();
		_operations.pruneExpired();
		_journal.pruneExpired();
		_fileStaging.pruneExpired();
	});
	_operationSweepTimer.start();

	updateServerState();
}

Bridge::~Bridge() {
	_operationSweepTimer.stop();
	if (_server) {
		_server->stop();
	}
}

bool Bridge::isRunning() const {
	return _server && _server->isListening();
}

uint16 Bridge::port() const {
	return _server ? _server->port() : 0;
}

Main::Session *Bridge::activeSession() const {
	return _session
		? _session
		: Core::App().activeAccount().maybeSession();
}

QString Bridge::activeAccountId() const {
	const auto session = activeSession();
	if (session && session->user()) {
		return QString::number(session->userId().bare);
	}
	return QString();
}

void Bridge::updateServerState() {
	const auto &settings = GlobalSettings();
	if (!settings.enabled()) {
		_activePort = 0;
		_server->stop();
		syncStateWithPolicy();
		return;
	}

	if (!_server->isListening() || _activePort != settings.port()) {
		if (_server->start(settings.port())) {
			_activePort = settings.port();
		} else {
			_activePort = 0;
		}
	}
	syncStateWithPolicy();
}

void Bridge::syncStateWithPolicy() {
	const auto &profiles = GlobalSettings().policy().profiles();
	QHash<QString, QString> currentHashes;
	for (const auto &profile : profiles) {
		if (profile.enabled && !profile.tokenHash.isEmpty()) {
			currentHashes.insert(profile.id, profile.tokenHash);
		}
	}

	for (auto it = _lastProfileTokenHashes.cbegin();
		it != _lastProfileTokenHashes.cend();
		++it) {
		const auto curIt = currentHashes.constFind(it.key());
		if (curIt == currentHashes.cend() || curIt.value() != it.value()) {
			if (_server) {
				_server->disconnectProfile(it.key());
			}
			_operations.onProfileRevoked(it.key());
			_journal.onProfileRevoked(it.key());
			_fileStaging.revokeProfile(it.key());
		}
	}
	_lastProfileTokenHashes = std::move(currentHashes);
}

void Bridge::setSession(Main::Session *session) {
	const auto nextAccountId = (session && session->user())
		? QString::number(session->userId().bare)
		: QString();
	if (!_lastAccountId.isEmpty() && _lastAccountId != nextAccountId) {
		_operations.onAccountDeactivated(_lastAccountId);
	}
	_lastAccountId = nextAccountId;

	_session = session;
	_sessionLifetime.destroy();

	if (_server) {
		_server->disconnectAllExceptAccount(activeAccountId());
	}

	if (_session) {
		_session->data().newItemAdded(
		) | rpl::on_next([=](not_null<HistoryItem*> item) {
			onNewItemAdded(item);
		}, _sessionLifetime);
	}
}

void Bridge::onNewItemAdded(not_null<HistoryItem*> item) {
	if (!_server || !_server->isListening() || _server->sseClientCount() == 0) {
		return;
	}

	const auto peer = item->history()->peer;
	if (!peer) {
		return;
	}
	const auto currentAccount = activeAccountId();
	if (currentAccount.isEmpty()) {
		return;
	}

	const auto &policy = GlobalSettings().policy();
	const auto peerId = peer->id.value;

	QJsonObject data = ItemToJson(item);
	data[u"event"_q] = u"new_message"_q;
	_server->broadcastEvent(
		u"message"_q,
		data,
		[&](const AgentBridge::Principal &principal) {
			return principal.accountId == currentAccount
				&& policy.authorize(
					principal,
					peerId,
					AgentBridge::ChatPermission::HistoryRead);
		});
}

HttpResponse Bridge::checkChatAccess(
		const AgentBridge::Principal &principal,
		const QString &chatIdStr,
		AgentBridge::ChatPermission permission,
		uint64 &outPeerId) const {
	bool ok = false;
	const auto rawId = chatIdStr.toULongLong(&ok);
	if (!ok || rawId == 0) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"Invalid chat_id format"_q);
	}
	outPeerId = rawId;

	const auto &policy = GlobalSettings().policy();
	if (!policy.hasChatAccess(principal, rawId)) {
		return HttpResponse::Error(404, u"not_found"_q, u"Chat not found"_q);
	}
	if (!policy.authorize(principal, rawId, permission)) {
		const auto status = (permission == AgentBridge::ChatPermission::HistoryRead)
			? 404
			: 403;
		const auto code = (status == 404)
			? u"not_found"_q
			: u"permission_denied"_q;
		const auto msg = (status == 404)
			? u"Chat not found"_q
			: u"Permission denied for chat"_q;
		return HttpResponse::Error(status, code, msg);
	}
	return HttpResponse{};
}

HttpResponse Bridge::handleRequest(const HttpRequest &req) {
	const auto currentAccount = activeAccountId();
	if (currentAccount.isEmpty() || req.principal.accountId != currentAccount) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Bound account is not active"_q);
	}

	if (req.path == u"/api/status"_q) {
		if (req.method != u"GET"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use GET"_q);
		}
		return handleStatus(req);
	} else if (req.path == u"/api/v2/capabilities"_q) {
		if (req.method != u"GET"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use GET"_q);
		}
		return handleCapabilities(req);
	} else if (req.path == u"/api/v2/history"_q) {
		if (req.method != u"POST"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use POST"_q);
		}
		return handleCloudPageRequest(req, false);
	} else if (req.path == u"/api/v2/search"_q) {
		if (req.method != u"POST"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use POST"_q);
		}
		return handleCloudPageRequest(req, true);
	} else if (req.path == u"/api/v2/files/download"_q) {
		if (req.method != u"POST"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use POST"_q);
		}
		return handleDownloadFile(req);
	} else if (req.path == u"/api/v2/files/send"_q) {
		if (req.method != u"POST"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use POST"_q);
		}
		return handleSendFile(req);
	} else if (req.path == u"/api/chats"_q) {
		if (req.method != u"GET"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use GET"_q);
		}
		return handleGetChats(req);
	} else if (req.path == u"/api/events"_q) {
		if (req.method != u"GET"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use GET"_q);
		}
		return HttpResponse::SSE();
	} else if (req.path == u"/api/ui/open_chat"_q) {
		if (req.method != u"POST"_q) {
			return HttpResponse::Error(405, u"Method Not Allowed: use POST"_q);
		}
		return handleOpenChat(req);
	} else if (req.path == u"/api/user/regdate"_q
		|| req.path == u"/api/settings/backup/export"_q
		|| req.path == u"/api/settings/backup/import"_q) {
		return HttpResponse::Error(
			403,
			u"unsupported_for_agent"_q,
			u"Endpoint is not available to agent profiles"_q);
	}

	// Route /api/v2/operations/{id}(/cancel)?
	static const auto opRoute = QRegularExpression(
		u"^/api/v2/operations/([^/]+?)(?:/(cancel))?$"_q);
	const auto opMatch = opRoute.match(req.path);
	if (opMatch.hasMatch()) {
		const auto operationId = opMatch.captured(1);
		const auto action = opMatch.captured(2);
		if (action.isEmpty()) {
			if (req.method == u"GET"_q) {
				return handleGetOperation(req, operationId);
			}
			return HttpResponse::Error(405, u"Method Not Allowed: use GET"_q);
		} else if (action == u"cancel"_q) {
			if (req.method == u"POST"_q) {
				return handleCancelOperation(req, operationId);
			}
			return HttpResponse::Error(405, u"Method Not Allowed: use POST"_q);
		}
	}

	// Route /api/chats/{chat_id}(/(messages|read|typing))?
	static const auto chatRoute = QRegularExpression(
		u"^/api/chats/([^/]+)(?:/(messages|read|typing))?$"_q);
	const auto match = chatRoute.match(req.path);
	if (match.hasMatch()) {
		const auto chatIdStr = match.captured(1);
		const auto action = match.captured(2);

		if (action.isEmpty()) {
			if (req.method == u"GET"_q) {
				return handleGetChat(req, chatIdStr);
			}
			return HttpResponse::Error(405, u"Method Not Allowed: use GET"_q);
		} else if (action == u"messages"_q) {
			if (req.method == u"GET"_q) {
				return handleGetMessages(req, chatIdStr);
			} else if (req.method == u"POST"_q) {
				return handleSendMessage(req, chatIdStr);
			}
			return HttpResponse::Error(405, u"Method Not Allowed"_q);
		} else if (action == u"read"_q) {
			if (req.method == u"POST"_q) {
				return handleMarkRead(req, chatIdStr);
			}
			return HttpResponse::Error(405, u"Method Not Allowed: use POST"_q);
		} else if (action == u"typing"_q) {
			if (req.method == u"POST"_q) {
				return handleSendTyping(req, chatIdStr);
			}
			return HttpResponse::Error(405, u"Method Not Allowed: use POST"_q);
		}
	}

	return HttpResponse::Error(404, u"not_found"_q, u"Endpoint Not Found"_q);
}

HttpResponse Bridge::handleStatus(const HttpRequest &req) {
	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"client"_q] = u"WickedGram Desktop"_q;
	res[u"bridge_listening"_q] = isRunning();
	res[u"bridge_port"_q] = int(port());
	res[u"logged_in"_q] = (activeSession() != nullptr);
	res[u"account_active"_q] = true;
	res[u"profile_id"_q] = req.principal.profileId;
	res[u"account_id"_q] = req.principal.accountId;
	return HttpResponse::Json(200, res);
}

HttpResponse Bridge::handleCapabilities(const HttpRequest &req) {
	const auto &policy = GlobalSettings().policy();
	const auto *profile = policy.profileById(req.principal.profileId);
	if (!profile || !profile->enabled) {
		return HttpResponse::Error(
			403,
			u"profile_disabled"_q,
			u"Profile is disabled"_q);
	}

	QSet<QString> grantedPerms;
	for (const auto &chat : profile->allowedChats) {
		for (const auto perm : chat.permissions) {
			grantedPerms.insert(AgentBridge::PermissionToString(perm));
		}
	}
	QJsonArray permArray;
	for (const auto &permName : grantedPerms) {
		permArray.append(permName);
	}

	QJsonObject features;
	features[u"operations"_q] = true;
	features[u"cloud_history"_q] = true;
	features[u"cloud_search"_q] = true;
	features[u"files_download"_q] = true;
	features[u"files_send"_q] = true;

	QJsonObject limits;
	limits[u"page_messages_max"_q] = 100;
	limits[u"response_json_max_bytes"_q] =
		AgentBridge::OperationManager::kMaxResultJsonBytes;
	limits[u"active_operations_per_profile"_q] =
		AgentBridge::OperationManager::kMaxActivePerProfile;
	limits[u"active_operations_total"_q] =
		AgentBridge::OperationManager::kMaxActiveTotal;
	limits[u"read_timeout_seconds"_q] =
		AgentBridge::OperationManager::kReadTimeoutMs / 1000;
	limits[u"file_timeout_seconds"_q] =
		AgentBridge::OperationManager::kFileTimeoutMs / 1000;
	limits[u"file_max_bytes"_q] = 52428800;
	limits[u"staging_max_bytes"_q] = 524288000;
	limits[u"concurrent_transfers_per_profile"_q] = 2;

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"api_version"_q] = 2;
	res[u"profile_id"_q] = req.principal.profileId;
	res[u"account_id"_q] = req.principal.accountId;
	res[u"allowed_chat_count"_q] = int(profile->allowedChats.size());
	res[u"permissions"_q] = permArray;
	res[u"features"_q] = features;
	res[u"limits"_q] = limits;
	return HttpResponse::Json(200, res);
}

HttpResponse Bridge::handleCloudPageRequest(
		const HttpRequest &req,
		bool isSearch) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	const auto chatIdStr = req.body.value(u"chat_id"_q).toVariant().toString().trimmed();
	const auto perm = isSearch
		? AgentBridge::ChatPermission::MessagesSearch
		: AgentBridge::ChatPermission::HistoryRead;
	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(req.principal, chatIdStr, perm, rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	const auto normalizedQuery = isSearch
		? AgentBridge::NormalizeSearchQuery(req.body.value(u"query"_q).toString())
		: QString();
	if (isSearch && normalizedQuery.isEmpty()) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"Search query must not be empty"_q);
	}

	int limit = 50;
	if (req.body.contains(u"limit"_q)) {
		const auto limitVal = req.body.value(u"limit"_q);
		if (!limitVal.isDouble()) {
			return HttpResponse::Error(
				400,
				u"invalid_request"_q,
				u"limit must be an integer between 1 and 100"_q);
		}
		limit = std::clamp(int(limitVal.toInteger(50)), 1, 100);
	}

	const auto kindStr = isSearch ? u"search"_q : u"history"_q;
	const auto nowMs = QDateTime::currentMSecsSinceEpoch();
	std::optional<AgentBridge::CloudCursor> prevCursor;
	const auto cursorStr = req.body.value(u"cursor"_q).toString().trimmed();
	if (!cursorStr.isEmpty()) {
		const auto decoded = _cursorCodec.decode(
			cursorStr,
			req.principal.profileId,
			req.principal.accountId,
			chatIdStr,
			kindStr,
			normalizedQuery,
			nowMs);
		if (!decoded) {
			return HttpResponse::Error(
				400,
				decoded.error(),
				u"Invalid or expired cursor"_q);
		}
		prevCursor = *decoded;
	}

	const auto cancelHook = std::make_shared<Fn<void()>>();
	const auto opKind = isSearch
		? AgentBridge::OperationKind::MessagesSearch
		: AgentBridge::OperationKind::HistoryRead;

	auto created = _operations.create({
		.principal = req.principal,
		.kind = opKind,
		.peerId = rawId,
		.requiredPermission = perm,
		.onCancel = [cancelHook] {
			if (*cancelHook) {
				(*cancelHook)();
			}
		},
	});
	if (!created) {
		return HttpResponse::Error(
			429,
			created.error().code,
			created.error().message,
			created.error().retryAfterSeconds);
	}

	const auto opId = *created;
	const auto offsetId = prevCursor ? prevCursor->offsetId : qint64(0);
	const auto principal = req.principal;

	auto onFetched = [=, this](Api::AgentHistoryResult rpcResult) {
		if (!_operations.isActive(opId)) {
			return;
		}
		if (activeAccountId() != principal.accountId) {
			_operations.fail(
				opId,
				u"account_inactive"_q,
				u"Bound account is no longer active"_q);
			return;
		}
		if (!GlobalSettings().policy().authorize(principal, rawId, perm)) {
			_operations.fail(
				opId,
				u"permission_denied"_q,
				u"Chat access was revoked before completion"_q);
			return;
		}
		if (!rpcResult.ok) {
			_operations.fail(
				opId,
				rpcResult.errorCode,
				rpcResult.errorMessage,
				rpcResult.retryAfterSeconds);
			return;
		}

		const auto page = AgentBridge::BuildCloudPage(
			rpcResult.messages,
			prevCursor,
			principal,
			chatIdStr,
			kindStr,
			normalizedQuery,
			rpcResult.relatedChatId,
			_cursorCodec,
			QDateTime::currentMSecsSinceEpoch());
		if (!page) {
			_operations.fail(
				opId,
				page.error(),
				u"Cloud pagination stalled without boundary progress"_q);
			return;
		}

		_operations.complete(opId, page->toJson());
	};

	_operations.markRunning(opId, AgentBridge::DispatchPhase::Dispatched);
	*cancelHook = isSearch
		? Api::AgentHistory::SearchMessages(
			session,
			PeerId(rawId),
			normalizedQuery,
			offsetId,
			limit,
			std::move(onFetched))
		: Api::AgentHistory::FetchHistory(
			session,
			PeerId(rawId),
			offsetId,
			limit,
			std::move(onFetched));

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"operation_id"_q] = opId;
	res[u"kind"_q] = AgentBridge::OperationKindToString(opKind);
	res[u"state"_q] = u"running"_q;
	return HttpResponse::Json(202, res);
}

HttpResponse Bridge::handleDownloadFile(const HttpRequest &req) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	const auto chatIdStr = req.body.value(u"chat_id"_q).toVariant().toString().trimmed();
	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(
		req.principal,
		chatIdStr,
		AgentBridge::ChatPermission::AttachmentsRead,
		rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	bool msgOk = false;
	const auto messageId = req.body.value(u"message_id"_q).toVariant().toLongLong(&msgOk);
	if (!msgOk || messageId <= 0) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"message_id must be a positive integer"_q);
	}

	const auto mediaKind = req.body.value(u"media_kind"_q).toString().trimmed();
	if (mediaKind != u"document"_q && mediaKind != u"photo"_q) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"media_kind must be 'document' or 'photo'"_q);
	}

	if (!_fileStaging.tryAcquireTransferSlot(req.principal.profileId)) {
		return HttpResponse::Error(
			429,
			u"busy"_q,
			u"Profile concurrent transfer limit (2) reached"_q,
			1);
	}

	const auto partRes = _fileStaging.allocatePartFile(req.principal.profileId);
	if (!partRes) {
		_fileStaging.releaseTransferSlot(req.principal.profileId);
		return HttpResponse::Error(
			500,
			partRes.error().code,
			partRes.error().message);
	}
	const auto partPath = *partRes;
	const auto cancelHook = std::make_shared<Fn<void()>>();
	const auto slotReleased = std::make_shared<bool>(false);
	const auto releaseOnce = [this, slotReleased, profileId = req.principal.profileId] {
		if (!*slotReleased) {
			*slotReleased = true;
			_fileStaging.releaseTransferSlot(profileId);
		}
	};

	auto created = _operations.create({
		.principal = req.principal,
		.kind = AgentBridge::OperationKind::FileDownload,
		.peerId = rawId,
		.requiredPermission = AgentBridge::ChatPermission::AttachmentsRead,
		.onCancel = [this, cancelHook, releaseOnce, partPath] {
			if (*cancelHook) {
				(*cancelHook)();
			}
			_fileStaging.removePartFile(partPath);
			releaseOnce();
		},
	});
	if (!created) {
		_fileStaging.removePartFile(partPath);
		releaseOnce();
		return HttpResponse::Error(
			429,
			created.error().code,
			created.error().message,
			created.error().retryAfterSeconds);
	}

	const auto opId = *created;
	const auto principal = req.principal;
	_operations.markRunning(opId, AgentBridge::DispatchPhase::Dispatched);

	*cancelHook = Api::AgentDownloads::DownloadAttachment(
		session,
		PeerId(rawId),
		messageId,
		mediaKind,
		partPath,
		[this, opId](qint64 processed, qint64 total) {
			_operations.updateProgress(opId, processed, total);
		},
		[this, opId, principal, rawId, partPath, releaseOnce](
				Api::AgentDownloadOutcome outcome) {
			releaseOnce();
			if (!_operations.isActive(opId)) {
				_fileStaging.removePartFile(partPath);
				return;
			}
			if (activeAccountId() != principal.accountId) {
				_fileStaging.removePartFile(partPath);
				_operations.fail(
					opId,
					u"account_inactive"_q,
					u"Bound account is no longer active"_q);
				return;
			}
			if (!GlobalSettings().policy().authorize(
					principal,
					rawId,
					AgentBridge::ChatPermission::AttachmentsRead)) {
				_fileStaging.removePartFile(partPath);
				_operations.fail(
					opId,
					u"permission_denied"_q,
					u"Attachment access revoked before completion"_q);
				return;
			}
			if (!outcome.ok) {
				_fileStaging.removePartFile(partPath);
				_operations.fail(
					opId,
					outcome.errorCode,
					outcome.errorMessage,
					outcome.retryAfterSeconds);
				return;
			}
			AgentBridge::FinalizeDownloadPart(
				_operations,
				_fileStaging,
				opId,
				principal,
				rawId,
				partPath,
				outcome.fileName,
				outcome.mimeType,
				outcome.expectedSize);
		});

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"operation_id"_q] = opId;
	res[u"kind"_q] = AgentBridge::OperationKindToString(
		AgentBridge::OperationKind::FileDownload);
	res[u"state"_q] = u"running"_q;
	return HttpResponse::Json(202, res);
}

HttpResponse Bridge::handleSendFile(const HttpRequest &req) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	const auto chatIdStr = req.body.value(u"chat_id"_q).toVariant().toString().trimmed();
	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(
		req.principal,
		chatIdStr,
		AgentBridge::ChatPermission::FilesSend,
		rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	const auto kind = req.body.value(u"kind"_q).toString().trimmed();
	if (kind != u"document"_q && kind != u"photo"_q) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"kind must be 'document' or 'photo'"_q);
	}

	const auto sourcePath = req.body.value(u"source_path"_q).toString().trimmed();
	if (sourcePath.isEmpty()) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"source_path is required"_q);
	}

	const auto caption = req.body.value(u"caption"_q).toString();
	if (caption.size() > 4096) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"caption exceeds 4096 characters"_q);
	}

	qint64 replyTo = 0;
	if (req.body.contains(u"reply_to"_q) && !req.body.value(u"reply_to"_q).isNull()) {
		bool replyOk = false;
		replyTo = req.body.value(u"reply_to"_q).toVariant().toLongLong(&replyOk);
		if (!replyOk || replyTo <= 0) {
			return HttpResponse::Error(
				400,
				u"invalid_request"_q,
				u"reply_to must be a positive integer"_q);
		}
	}

	const auto clientRequestId = req.body.value(u"client_request_id"_q).toString().trimmed();
	if (!AgentBridge::IsValidUuid(clientRequestId)) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"client_request_id must be a valid UUID"_q);
	}

	// Idempotency lookup BEFORE opening or staging source_path
	const auto requestHash = AgentBridge::CanonicalSendRequestHash(
		chatIdStr,
		kind,
		caption,
		replyTo,
		sourcePath);
	const auto lookup = _journal.lookupOrCheckConflict(
		req.principal,
		clientRequestId,
		requestHash);
	if (!lookup) {
		const auto &err = lookup.error();
		return HttpResponse::Error(
			err.httpStatus,
			err.code,
			err.message,
			(err.httpStatus == 429) ? 5 : 0);
	}
	if (lookup->has_value()) {
		const auto &existing = **lookup;
		QJsonObject res;
		res[u"status"_q] = u"ok"_q;
		res[u"operation_id"_q] = existing.operationId;
		res[u"kind"_q] = AgentBridge::OperationKindToString(
			AgentBridge::OperationKind::FileSend);
		res[u"state"_q] = AgentBridge::OperationStateToString(existing.state);
		res[u"idempotent_replay"_q] = true;
		if (existing.serverMessageId > 0) {
			res[u"server_message_id"_q] = existing.serverMessageId;
		}
		return HttpResponse::Json(202, res);
	}

	const auto *profile = GlobalSettings().policy().profileById(
		req.principal.profileId);
	if (!profile) {
		return HttpResponse::Error(
			403,
			u"profile_disabled"_q,
			u"Profile not found"_q);
	}

	const auto staged = _fileStaging.stageUploadSource(
		req.principal.profileId,
		sourcePath,
		profile->uploadRoots);
	if (!staged) {
		const auto &err = staged.error();
		const auto status = (err.code == u"file_too_large"_q)
			? 413
			: (err.code == u"staging_full"_q)
			? 429
			: 403;
		return HttpResponse::Error(status, err.code, err.message);
	}

	if (!_fileStaging.tryAcquireTransferSlot(req.principal.profileId)) {
		_fileStaging.removeStagedFile(staged->stagedPath);
		return HttpResponse::Error(
			429,
			u"busy"_q,
			u"Profile concurrent transfer limit (2) reached"_q,
			1);
	}

	const auto stagedPath = staged->stagedPath;
	const auto cancelHook = std::make_shared<Fn<void()>>();
	const auto slotReleased = std::make_shared<bool>(false);
	const auto releaseOnce = [this, slotReleased, profileId = req.principal.profileId] {
		if (!*slotReleased) {
			*slotReleased = true;
			_fileStaging.releaseTransferSlot(profileId);
		}
	};

	auto created = _operations.create({
		.principal = req.principal,
		.kind = AgentBridge::OperationKind::FileSend,
		.peerId = rawId,
		.requiredPermission = AgentBridge::ChatPermission::FilesSend,
		.onCancel = [this, cancelHook, releaseOnce, stagedPath] {
			if (*cancelHook) {
				(*cancelHook)();
			}
			_fileStaging.removeStagedFile(stagedPath);
			releaseOnce();
		},
	});
	if (!created) {
		_fileStaging.removeStagedFile(stagedPath);
		releaseOnce();
		return HttpResponse::Error(
			429,
			created.error().code,
			created.error().message,
			created.error().retryAfterSeconds);
	}

	const auto opId = *created;
	const auto nowMs = QDateTime::currentMSecsSinceEpoch();
	const auto reserved = _journal.reserve({
		.clientRequestId = clientRequestId,
		.profileId = req.principal.profileId,
		.accountId = req.principal.accountId,
		.peerId = rawId,
		.requestHash = requestHash,
		.fileSha256 = staged->sha256,
		.operationId = opId,
		.state = AgentBridge::OperationState::Queued,
		.dispatchPhase = AgentBridge::DispatchPhase::BeforeDispatch,
		.createdAtMs = nowMs,
		.updatedAtMs = nowMs,
	});
	if (!reserved) {
		_operations.fail(opId, reserved.error().code, reserved.error().message);
		_fileStaging.removeStagedFile(stagedPath);
		releaseOnce();
		return HttpResponse::Error(
			reserved.error().httpStatus,
			reserved.error().code,
			reserved.error().message);
	}

	if (!_journal.updateFileSha256AndMarkDispatched(
			req.principal,
			clientRequestId,
			staged->sha256)) {
		_operations.fail(
			opId,
			u"journal_io_error"_q,
			u"Failed to record pre-dispatch state in journal"_q);
		_fileStaging.removeStagedFile(stagedPath);
		releaseOnce();
		return HttpResponse::Error(
			500,
			u"journal_io_error"_q,
			u"Failed to persist journal before dispatch"_q);
	}

	_operations.markRunning(opId, AgentBridge::DispatchPhase::Dispatched);
	const auto principal = req.principal;

	*cancelHook = Api::AgentUploads::SendStagedFile(
		session,
		PeerId(rawId),
		stagedPath,
		kind,
		caption,
		replyTo,
		[this, opId, principal, clientRequestId, stagedPath, releaseOnce](
				Api::AgentUploadOutcome outcome) {
			releaseOnce();
			_fileStaging.removeStagedFile(stagedPath);
			if (!outcome.ok) {
				if (_operations.isActive(opId)) {
					_operations.fail(
						opId,
						outcome.errorCode,
						outcome.errorMessage);
				}
				_journal.recordTerminal(
					principal,
					clientRequestId,
					AgentBridge::OperationState::Failed,
					0,
					outcome.errorCode,
					outcome.errorMessage);
				return;
			}
			AgentBridge::CompleteSendOperation(
				_operations,
				_journal,
				_fileStaging,
				opId,
				principal,
				clientRequestId,
				stagedPath,
				outcome.serverMessageId);
		});

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"operation_id"_q] = opId;
	res[u"kind"_q] = AgentBridge::OperationKindToString(
		AgentBridge::OperationKind::FileSend);
	res[u"state"_q] = u"running"_q;
	return HttpResponse::Json(202, res);
}

HttpResponse Bridge::handleGetOperation(
		const HttpRequest &req,
		const QString &operationId) {
	const auto &policy = GlobalSettings().policy();
	const auto currentAccount = activeAccountId();
	const auto snap = _operations.snapshot(
		req.principal,
		operationId,
		policy,
		currentAccount);
	if (!snap) {
		if (snap.error() == AgentBridge::OperationLookupError::NotFound) {
			if (const auto jEntry = _journal.findByOperationId(
					req.principal,
					operationId)) {
				if (policy.authorize(
						req.principal,
						jEntry->peerId,
						AgentBridge::ChatPermission::FilesSend)) {
					return HttpResponse::Json(
						200,
						jEntry->toOperationRecord(true).toJson());
				}
			}
		}
		return OperationLookupErrorResponse(snap.error());
	}
	return HttpResponse::Json(200, snap->toJson());
}

HttpResponse Bridge::handleCancelOperation(
		const HttpRequest &req,
		const QString &operationId) {
	const auto res = _operations.cancel(
		req.principal,
		operationId,
		GlobalSettings().policy(),
		activeAccountId());
	if (!res) {
		return OperationLookupErrorResponse(res.error());
	}
	return HttpResponse::Json(200, res->toJson());
}

HttpResponse Bridge::handleGetChats(const HttpRequest &req) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	int limit = 50;
	const auto limitIt = req.query.find(u"limit"_q);
	if (limitIt != req.query.end()) {
		limit = std::clamp(limitIt->second.toInt(), 1, 200);
	}

	const auto queryIt = req.query.find(u"query"_q);
	const auto searchQuery = (queryIt != req.query.end())
		? queryIt->second.toLower()
		: QString();

	const auto &policy = GlobalSettings().policy();

	QJsonArray chatsArray;
	const auto list = session->data().chatsList();
	if (list && list->indexed()) {
		for (const auto &row : list->indexed()->all()) {
			const auto key = row->key();
			const auto history = key.history();
			const auto peer = key.peer();
			if (!peer) {
				continue;
			}

			// Enforce ACL before search filtering and before limit
			if (!policy.authorize(
					req.principal,
					peer->id.value,
					AgentBridge::ChatPermission::HistoryRead)) {
				continue;
			}

			if (!searchQuery.isEmpty()) {
				const auto titleMatches = peer->name().toLower().contains(searchQuery);
				const auto usernameMatches = peer->username().toLower().contains(searchQuery);
				if (!titleMatches && !usernameMatches) {
					continue;
				}
			}

			chatsArray.append(PeerToJson(peer, history));
			if (chatsArray.size() >= limit) {
				break;
			}
		}
	}

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"count"_q] = chatsArray.size();
	res[u"chats"_q] = chatsArray;
	return HttpResponse::Json(200, res);
}

HttpResponse Bridge::handleGetChat(const HttpRequest &req, const QString &chatIdStr) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(
		req.principal,
		chatIdStr,
		AgentBridge::ChatPermission::HistoryRead,
		rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	const auto peer = session->data().peerLoaded(PeerId(rawId));
	if (!peer) {
		return HttpResponse::Error(404, u"not_found"_q, u"Chat not found"_q);
	}

	const auto history = session->data().historyLoaded(peer);
	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"chat"_q] = PeerToJson(peer, history);
	return HttpResponse::Json(200, res);
}

HttpResponse Bridge::handleGetMessages(const HttpRequest &req, const QString &chatIdStr) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(
		req.principal,
		chatIdStr,
		AgentBridge::ChatPermission::HistoryRead,
		rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	const auto history = session->data().historyLoaded(PeerId(rawId));
	if (!history) {
		return HttpResponse::Error(404, u"not_found"_q, u"Chat not found"_q);
	}

	int limit = 30;
	const auto limitIt = req.query.find(u"limit"_q);
	if (limitIt != req.query.end()) {
		limit = std::clamp(limitIt->second.toInt(), 1, 100);
	}

	std::vector<not_null<HistoryItem*>> allItems;
	for (const auto &block : history->blocks) {
		for (const auto &view : block->messages) {
			allItems.push_back(view->data());
		}
	}

	QJsonArray messagesArray;
	const auto startIdx = (int(allItems.size()) > limit)
		? (int(allItems.size()) - limit)
		: 0;
	for (auto i = startIdx; i < int(allItems.size()); ++i) {
		messagesArray.append(ItemToJson(allItems[i]));
	}

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"chat_id"_q] = chatIdStr;
	res[u"count"_q] = messagesArray.size();
	res[u"messages"_q] = messagesArray;
	return HttpResponse::Json(200, res);
}

HttpResponse Bridge::handleSendMessage(const HttpRequest &req, const QString &chatIdStr) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(
		req.principal,
		chatIdStr,
		AgentBridge::ChatPermission::MessagesSend,
		rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	const auto text = req.body.value(u"text"_q).toString().trimmed();
	if (text.isEmpty()) {
		return HttpResponse::Error(
			400,
			u"invalid_request"_q,
			u"Missing or empty 'text' in body"_q);
	}

	const auto peer = session->data().peerLoaded(PeerId(rawId));
	if (!peer) {
		return HttpResponse::Error(404, u"not_found"_q, u"Chat not found"_q);
	}

	const auto replyToVal = req.body.value(u"reply_to"_q).toVariant().toLongLong();

	const auto history = session->data().history(peer);
	auto message = Api::MessageToSend(Api::SendAction(history));
	message.textWithTags = { text, {} };
	if (replyToVal != 0) {
		message.action.replyTo.messageId = { history->peer->id, MsgId(replyToVal) };
	}
	message.action.clearDraft = false;
	session->api().sendMessage(std::move(message));

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"chat_id"_q] = chatIdStr;
	res[u"sent"_q] = true;
	return HttpResponse::Json(200, res);
}

HttpResponse Bridge::handleMarkRead(const HttpRequest &req, const QString &chatIdStr) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(
		req.principal,
		chatIdStr,
		AgentBridge::ChatPermission::ChatsMarkRead,
		rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	const auto peer = session->data().peerLoaded(PeerId(rawId));
	if (!peer) {
		return HttpResponse::Error(404, u"not_found"_q, u"Chat not found"_q);
	}

	const auto history = session->data().history(peer);
	session->data().histories().readInbox(history);

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"chat_id"_q] = chatIdStr;
	res[u"marked_read"_q] = true;
	return HttpResponse::Json(200, res);
}

HttpResponse Bridge::handleSendTyping(const HttpRequest &req, const QString &chatIdStr) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(
		req.principal,
		chatIdStr,
		AgentBridge::ChatPermission::PresenceTyping,
		rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	const auto peer = session->data().peerLoaded(PeerId(rawId));
	if (!peer) {
		return HttpResponse::Error(404, u"not_found"_q, u"Chat not found"_q);
	}

	const auto history = session->data().history(peer);
	session->sendProgressManager().update(history, Api::SendProgressType::Typing);

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"chat_id"_q] = chatIdStr;
	res[u"action"_q] = u"typing"_q;
	return HttpResponse::Json(200, res);
}

HttpResponse Bridge::handleOpenChat(const HttpRequest &req) {
	const auto session = activeSession();
	if (!session) {
		return HttpResponse::Error(
			403,
			u"account_inactive"_q,
			u"Client not logged in"_q);
	}

	const auto chatIdStr = req.body.value(u"chat_id"_q).toVariant().toString().trimmed();
	uint64 rawId = 0;
	const auto accessErr = checkChatAccess(
		req.principal,
		chatIdStr,
		AgentBridge::ChatPermission::UiOpen,
		rawId);
	if (accessErr.status != 200) {
		return accessErr;
	}

	const auto peer = session->data().peerLoaded(PeerId(rawId));
	if (!peer) {
		return HttpResponse::Error(404, u"not_found"_q, u"Chat not found"_q);
	}

	if (const auto window = Core::App().activeWindow()) {
		if (const auto controller = window->sessionController()) {
			controller->showPeerHistory(PeerId(rawId));
			window->activate();
		}
	}

	QJsonObject res;
	res[u"status"_q] = u"ok"_q;
	res[u"chat_id"_q] = chatIdStr;
	res[u"opened"_q] = true;
	return HttpResponse::Json(200, res);
}

} // namespace Agent
