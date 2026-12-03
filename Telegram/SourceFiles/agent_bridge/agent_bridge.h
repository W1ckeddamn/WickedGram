/*
This file is part of WickedGram Desktop,
an open-source fork of Telegram Desktop.
*/
#pragma once

#include "agent_bridge/agent_files.h"
#include "agent_bridge/agent_operation_journal.h"
#include "agent_bridge/agent_operations.h"
#include "agent_bridge/agent_policy.h"
#include "agent_bridge/agent_serialization.h"
#include "agent_bridge/agent_server.h"
#include "agent_bridge/agent_settings.h"
#include "storage/storage_agent_files.h"

#include <QtCore/QHash>
#include <QtCore/QTimer>
#include <rpl/lifetime.h>
#include <memory>

class HistoryItem;
class History;
class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Agent {

class Bridge final {
public:
	static void Start();
	static void Finish();
	[[nodiscard]] static Bridge &Instance();

	Bridge();
	~Bridge();

	[[nodiscard]] bool isRunning() const;
	[[nodiscard]] uint16 port() const;

	void setSession(Main::Session *session);

private:
	[[nodiscard]] Main::Session *activeSession() const;
	[[nodiscard]] QString activeAccountId() const;

	HttpResponse handleRequest(const HttpRequest &req);
	HttpResponse checkChatAccess(
		const AgentBridge::Principal &principal,
		const QString &chatIdStr,
		AgentBridge::ChatPermission permission,
		uint64 &outPeerId) const;

	HttpResponse handleStatus(const HttpRequest &req);
	HttpResponse handleCapabilities(const HttpRequest &req);
	HttpResponse handleCloudPageRequest(const HttpRequest &req, bool isSearch);
	HttpResponse handleDownloadFile(const HttpRequest &req);
	HttpResponse handleSendFile(const HttpRequest &req);
	HttpResponse handleGetOperation(
		const HttpRequest &req,
		const QString &operationId);
	HttpResponse handleCancelOperation(
		const HttpRequest &req,
		const QString &operationId);
	HttpResponse handleGetChats(const HttpRequest &req);
	HttpResponse handleGetChat(const HttpRequest &req, const QString &chatIdStr);
	HttpResponse handleGetMessages(const HttpRequest &req, const QString &chatIdStr);
	HttpResponse handleSendMessage(const HttpRequest &req, const QString &chatIdStr);
	HttpResponse handleMarkRead(const HttpRequest &req, const QString &chatIdStr);
	HttpResponse handleSendTyping(const HttpRequest &req, const QString &chatIdStr);
	HttpResponse handleOpenChat(const HttpRequest &req);

	void onNewItemAdded(not_null<HistoryItem*> item);
	void updateServerState();
	void syncStateWithPolicy();

	std::unique_ptr<Server> _server;
	AgentBridge::OperationManager _operations;
	AgentBridge::OperationJournal _journal;
	AgentBridge::CursorCodec _cursorCodec;
	Storage::AgentFileStaging _fileStaging;
	QTimer _operationSweepTimer;
	Main::Session *_session = nullptr;
	QString _lastAccountId;
	QHash<QString, QString> _lastProfileTokenHashes;
	uint16 _activePort = 0;

	rpl::lifetime _sessionLifetime;
	rpl::lifetime _lifetime;
};

} // namespace Agent
