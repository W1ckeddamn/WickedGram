/*
This file is part of WickedGram Desktop,
an open-source fork of Telegram Desktop.
*/
#pragma once

#include "agent_bridge/agent_policy.h"
#include "base/basic_types.h"
#include "base/expected.h"
#include "base/flat_map.h"

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <vector>

namespace Agent {

struct HttpRequest {
	QString method;
	QString path;
	base::flat_map<QString, QString> query;
	base::flat_map<QString, QString> headers;
	QJsonObject body;
	AgentBridge::Principal principal;
	bool isSSE = false;
};

struct HttpResponse {
	int status = 200;
	QString contentType = u"application/json; charset=utf-8"_q;
	QByteArray body;
	bool isSSE = false;

	static HttpResponse Json(int status, const QJsonObject &obj);
	static HttpResponse Error(int status, const QString &message);
	static HttpResponse Error(
		int status,
		const QString &code,
		const QString &message,
		int retryAfterSeconds = 0);
	static HttpResponse SSE();
};

class Server final : public QObject {
public:
	static constexpr int kMaxHeaderBytes = 16 * 1024;
	static constexpr int kMaxBodyBytes = 64 * 1024;
	static constexpr int kDefaultRequestTimeoutMs = 5000;

	using Handler = Fn<HttpResponse(const HttpRequest &)>;
	using AuthResolver = Fn<base::expected<AgentBridge::Principal, AgentBridge::PolicyError>(
		const QString &tokenHash)>;
	using SseFilter = Fn<bool(const AgentBridge::Principal &principal)>;

	explicit Server(
		Handler handler,
		AuthResolver authResolver = {},
		QObject *parent = nullptr);
	~Server();

	void setAuthResolver(AuthResolver authResolver);
	void setRequestTimeoutMs(int timeoutMs);

	bool start(uint16 port);
	void stop();

	[[nodiscard]] bool isListening() const {
		return _server.isListening();
	}
	[[nodiscard]] uint16 port() const {
		return _server.serverPort();
	}
	[[nodiscard]] int sseClientCount() const {
		return int(_sseClients.size());
	}

	void broadcastEvent(
		const QString &eventName,
		const QJsonObject &data,
		const SseFilter &filter = {});
	void disconnectProfile(const QString &profileId);
	void disconnectAllExceptAccount(const QString &activeAccountId);

private:
	struct ClientContext {
		QByteArray buffer;
		bool headersParsed = false;
		bool hasContentLength = false;
		QString method;
		QString rawPath;
		base::flat_map<QString, QString> headers;
		int contentLength = 0;
		QPointer<QTimer> timeoutTimer;
	};

	struct SseClient {
		QPointer<QTcpSocket> socket;
		AgentBridge::Principal principal;
	};

	void onNewConnection();
	void onSocketReadyRead(QTcpSocket *socket);
	void onSocketDisconnected(QTcpSocket *socket);
	void onRequestTimeout(QTcpSocket *socket);

	void processRequest(QTcpSocket *socket, ClientContext ctx);
	void sendResponse(QTcpSocket *socket, const HttpResponse &res);
	void sendSsePing();

	Handler _handler;
	AuthResolver _authResolver;
	QTcpServer _server;
	int _requestTimeoutMs = kDefaultRequestTimeoutMs;

	base::flat_map<QTcpSocket*, ClientContext> _clients;
	std::vector<SseClient> _sseClients;
	QTimer _ssePingTimer;
};

} // namespace Agent
