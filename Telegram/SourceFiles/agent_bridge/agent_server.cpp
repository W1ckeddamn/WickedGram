/*
This file is part of WickedGram Desktop,
an open-source fork of Telegram Desktop.
*/
#include "agent_bridge/agent_server.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonParseError>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtNetwork/QHostAddress>
#include <algorithm>

namespace Agent {
namespace {

QString HttpStatusText(int status) {
	switch (status) {
	case 200: return u"OK"_q;
	case 201: return u"Created"_q;
	case 202: return u"Accepted"_q;
	case 204: return u"No Content"_q;
	case 400: return u"Bad Request"_q;
	case 401: return u"Unauthorized"_q;
	case 403: return u"Forbidden"_q;
	case 404: return u"Not Found"_q;
	case 405: return u"Method Not Allowed"_q;
	case 408: return u"Request Timeout"_q;
	case 409: return u"Conflict"_q;
	case 413: return u"Payload Too Large"_q;
	case 429: return u"Too Many Requests"_q;
	case 431: return u"Request Header Fields Too Large"_q;
	case 500: return u"Internal Server Error"_q;
	case 503: return u"Service Unavailable"_q;
	default: return u"Unknown"_q;
	}
}

QString DefaultErrorCode(int status) {
	switch (status) {
	case 400: return u"invalid_request"_q;
	case 401: return u"invalid_token"_q;
	case 403: return u"permission_denied"_q;
	case 404: return u"not_found"_q;
	case 405: return u"method_not_allowed"_q;
	case 408: return u"timeout"_q;
	case 409: return u"conflict"_q;
	case 413: return u"payload_too_large"_q;
	case 429: return u"busy"_q;
	case 431: return u"header_too_large"_q;
	case 503: return u"service_unavailable"_q;
	default: return u"internal_error"_q;
	}
}

} // namespace

HttpResponse HttpResponse::Json(int status, const QJsonObject &obj) {
	HttpResponse res;
	res.status = status;
	res.contentType = u"application/json; charset=utf-8"_q;
	res.body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
	return res;
}

HttpResponse HttpResponse::Error(int status, const QString &message) {
	return Error(status, DefaultErrorCode(status), message);
}

HttpResponse HttpResponse::Error(
		int status,
		const QString &code,
		const QString &message,
		int retryAfterSeconds) {
	QJsonObject obj;
	obj[u"status"_q] = u"error"_q;
	obj[u"code"_q] = code;
	obj[u"http_status"_q] = status;
	obj[u"message"_q] = message;
	obj[u"error"_q] = message;
	if (retryAfterSeconds > 0) {
		obj[u"retry_after_seconds"_q] = retryAfterSeconds;
	}
	return Json(status, obj);
}

HttpResponse HttpResponse::SSE() {
	HttpResponse res;
	res.status = 200;
	res.isSSE = true;
	return res;
}

Server::Server(
	Handler handler,
	AuthResolver authResolver,
	QObject *parent)
: QObject(parent)
, _handler(std::move(handler))
, _authResolver(std::move(authResolver)) {
	connect(&_server, &QTcpServer::newConnection, this, &Server::onNewConnection);
	connect(&_ssePingTimer, &QTimer::timeout, this, &Server::sendSsePing);
	_ssePingTimer.setInterval(15000);
}

Server::~Server() {
	stop();
}

void Server::setAuthResolver(AuthResolver authResolver) {
	_authResolver = std::move(authResolver);
}

void Server::setRequestTimeoutMs(int timeoutMs) {
	if (timeoutMs > 0) {
		_requestTimeoutMs = timeoutMs;
	}
}

bool Server::start(uint16 port) {
	stop();
	const auto success = _server.listen(QHostAddress::LocalHost, port);
	if (success) {
		_ssePingTimer.start();
	}
	return success;
}

void Server::stop() {
	_ssePingTimer.stop();
	for (const auto &client : _sseClients) {
		if (client.socket) {
			client.socket->disconnectFromHost();
		}
	}
	_sseClients.clear();

	for (const auto &[socket, ctx] : _clients) {
		if (ctx.timeoutTimer) {
			ctx.timeoutTimer->stop();
		}
		if (socket) {
			socket->disconnectFromHost();
		}
	}
	_clients.clear();

	if (_server.isListening()) {
		_server.close();
	}
}

void Server::onNewConnection() {
	while (_server.hasPendingConnections()) {
		auto socket = _server.nextPendingConnection();
		if (!socket) {
			continue;
		}

		// Security: verify local loopback origin
		const auto peer = socket->peerAddress();
		const auto isLoopback = peer.isLoopback()
			|| (peer == QHostAddress::LocalHost)
			|| (peer == QHostAddress::LocalHostIPv6)
			|| (peer == QHostAddress(u"127.0.0.1"_q));

		if (!isLoopback) {
			socket->abort();
			socket->deleteLater();
			continue;
		}

		ClientContext ctx;
		ctx.timeoutTimer = new QTimer(socket);
		ctx.timeoutTimer->setSingleShot(true);
		connect(ctx.timeoutTimer, &QTimer::timeout, this, [=] {
			onRequestTimeout(socket);
		});
		ctx.timeoutTimer->start(_requestTimeoutMs);

		_clients.emplace(socket, std::move(ctx));

		connect(socket, &QTcpSocket::readyRead, this, [=] {
			onSocketReadyRead(socket);
		});
		connect(socket, &QTcpSocket::disconnected, this, [=] {
			onSocketDisconnected(socket);
		});
	}
}

void Server::onRequestTimeout(QTcpSocket *socket) {
	const auto it = _clients.find(socket);
	if (it == _clients.end()) {
		return;
	}
	_clients.erase(it);
	sendResponse(
		socket,
		HttpResponse::Error(408, u"timeout"_q, u"Request assembly timed out"_q));
}

void Server::onSocketDisconnected(QTcpSocket *socket) {
	if (const auto it = _clients.find(socket); it != _clients.end()) {
		if (it->second.timeoutTimer) {
			it->second.timeoutTimer->stop();
		}
		_clients.erase(it);
	}

	_sseClients.erase(
		std::remove_if(
			_sseClients.begin(),
			_sseClients.end(),
			[=](const SseClient &c) {
				return !c.socket || c.socket.data() == socket;
			}),
		_sseClients.end());

	socket->deleteLater();
}

void Server::onSocketReadyRead(QTcpSocket *socket) {
	const auto it = _clients.find(socket);
	if (it == _clients.end()) {
		return;
	}
	auto &ctx = it->second;
	ctx.buffer.append(socket->readAll());

	const auto failRequest = [&](HttpResponse res) {
		if (ctx.timeoutTimer) {
			ctx.timeoutTimer->stop();
		}
		_clients.erase(socket);
		sendResponse(socket, res);
	};

	if (!ctx.headersParsed) {
		const auto headerEnd = ctx.buffer.indexOf("\r\n\r\n");
		if (headerEnd == -1) {
			if (ctx.buffer.size() > kMaxHeaderBytes) {
				failRequest(HttpResponse::Error(
					431,
					u"header_too_large"_q,
					u"HTTP headers exceed 16 KiB limit"_q));
			}
			return;
		}
		if (headerEnd > kMaxHeaderBytes) {
			failRequest(HttpResponse::Error(
				431,
				u"header_too_large"_q,
				u"HTTP headers exceed 16 KiB limit"_q));
			return;
		}

		const auto headerData = ctx.buffer.left(headerEnd);
		ctx.buffer.remove(0, headerEnd + 4);

		const auto lines = QString::fromUtf8(headerData).split(u"\r\n"_q);
		if (lines.isEmpty()) {
			failRequest(HttpResponse::Error(400, u"Malformed HTTP request"_q));
			return;
		}

		// Parse request line: METHOD PATH HTTP/1.x
		const auto reqLineParts = lines[0].split(' ', Qt::SkipEmptyParts);
		if (reqLineParts.size() != 3
			|| !reqLineParts[1].startsWith('/')
			|| !reqLineParts[2].startsWith(u"HTTP/1."_q)) {
			failRequest(HttpResponse::Error(400, u"Invalid HTTP request line"_q));
			return;
		}
		ctx.method = reqLineParts[0].toUpper();
		ctx.rawPath = reqLineParts[1];

		// Parse and validate headers
		auto contentLengthCount = 0;
		for (auto i = 1; i < lines.size(); ++i) {
			const auto colonIdx = lines[i].indexOf(':');
			if (colonIdx <= 0) {
				failRequest(HttpResponse::Error(400, u"Malformed HTTP header"_q));
				return;
			}
			const auto rawKey = lines[i].left(colonIdx);
			if (rawKey.contains(' ') || rawKey.contains('\t')) {
				failRequest(HttpResponse::Error(400, u"Invalid HTTP header name"_q));
				return;
			}
			const auto key = rawKey.trimmed().toLower();
			const auto val = lines[i].mid(colonIdx + 1).trimmed();

			if (key == u"content-length"_q) {
				++contentLengthCount;
				if (contentLengthCount > 1) {
					failRequest(HttpResponse::Error(
						400,
						u"Ambiguous Content-Length header"_q));
					return;
				}
				bool ok = false;
				const auto parsedLen = val.toLongLong(&ok);
				if (!ok || parsedLen < 0) {
					failRequest(HttpResponse::Error(
						400,
						u"Invalid Content-Length header"_q));
					return;
				}
				if (parsedLen > kMaxBodyBytes) {
					failRequest(HttpResponse::Error(
						413,
						u"payload_too_large"_q,
						u"Request body exceeds 64 KiB limit"_q));
					return;
				}
				ctx.hasContentLength = true;
				ctx.contentLength = static_cast<int>(parsedLen);
			} else if (key == u"transfer-encoding"_q) {
				failRequest(HttpResponse::Error(
					400,
					u"Transfer-Encoding is not supported"_q));
				return;
			}

			ctx.headers[key] = val;
		}

		// Reject browser Origin header immediately
		if (ctx.headers.find(u"origin"_q) != ctx.headers.end()) {
			failRequest(HttpResponse::Error(
				403,
				u"origin_rejected"_q,
				u"Browser Origin header is not allowed"_q));
			return;
		}

		ctx.headersParsed = true;
	}

	if (ctx.buffer.size() > kMaxBodyBytes) {
		failRequest(HttpResponse::Error(
			413,
			u"payload_too_large"_q,
			u"Request body exceeds 64 KiB limit"_q));
		return;
	}

	if (!ctx.hasContentLength && !ctx.buffer.isEmpty()) {
		failRequest(HttpResponse::Error(
			400,
			u"Request body sent without Content-Length"_q));
		return;
	}

	// Wait for body if Content-Length was specified
	if (ctx.contentLength > 0 && ctx.buffer.size() < ctx.contentLength) {
		return;
	}

	if (ctx.timeoutTimer) {
		ctx.timeoutTimer->stop();
	}
	auto readyCtx = std::move(ctx);
	_clients.erase(it);
	processRequest(socket, std::move(readyCtx));
}

void Server::processRequest(QTcpSocket *socket, ClientContext ctx) {
	if (ctx.headers.find(u"origin"_q) != ctx.headers.end()) {
		sendResponse(socket, HttpResponse::Error(
			403,
			u"origin_rejected"_q,
			u"Browser Origin header is not allowed"_q));
		return;
	}

	if (ctx.method == u"OPTIONS"_q) {
		sendResponse(socket, HttpResponse::Error(
			405,
			u"method_not_allowed"_q,
			u"OPTIONS is not supported"_q));
		return;
	}

	// Parse URL path and query string
	const auto url = QUrl(ctx.rawPath);
	const auto path = url.path();
	const auto urlQuery = QUrlQuery(url.query());

	base::flat_map<QString, QString> queryParams;
	for (const auto &[k, v] : urlQuery.queryItems()) {
		queryParams[k] = v;
	}

	// Authentication check: Bearer header only (no query-token bypass)
	QString bearerToken;
	const auto authIt = ctx.headers.find(u"authorization"_q);
	if (authIt != ctx.headers.end()) {
		const auto &val = authIt->second;
		if (val.startsWith(u"Bearer "_q, Qt::CaseInsensitive)) {
			bearerToken = val.mid(7).trimmed();
		}
	}

	if (bearerToken.isEmpty() || !_authResolver) {
		sendResponse(socket, HttpResponse::Error(
			401,
			u"invalid_token"_q,
			u"Unauthorized: Invalid or missing Bearer token"_q));
		return;
	}

	const auto tokenHash = AgentBridge::HashToken(bearerToken);
	const auto resolved = _authResolver(tokenHash);
	if (!resolved) {
		const auto err = resolved.error();
		const auto status = (err == AgentBridge::PolicyError::InvalidToken)
			? 401
			: 403;
		const auto code = AgentBridge::PolicyErrorCode(err);
		const auto msg = (err == AgentBridge::PolicyError::InvalidToken)
			? u"Unauthorized: Invalid or missing Bearer token"_q
			: (err == AgentBridge::PolicyError::ProfileDisabled)
			? u"Profile is disabled"_q
			: (err == AgentBridge::PolicyError::AccountInactive
				|| err == AgentBridge::PolicyError::AccountMismatch)
			? u"Bound account is not active"_q
			: u"Forbidden"_q;
		sendResponse(socket, HttpResponse::Error(status, code, msg));
		return;
	}

	// Parse JSON body strictly when present
	QJsonObject bodyObj;
	if (ctx.contentLength > 0) {
		QJsonParseError parseError;
		const auto doc = QJsonDocument::fromJson(
			ctx.buffer.left(ctx.contentLength),
			&parseError);
		if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
			sendResponse(socket, HttpResponse::Error(
				400,
				u"invalid_json"_q,
				u"Request body must be a valid JSON object"_q));
			return;
		}
		bodyObj = doc.object();
	}

	HttpRequest req;
	req.method = std::move(ctx.method);
	req.path = path;
	req.query = std::move(queryParams);
	req.headers = std::move(ctx.headers);
	req.body = std::move(bodyObj);
	req.principal = *resolved;

	// Dispatch to handler
	const auto res = _handler
		? _handler(req)
		: HttpResponse::Error(404, u"not_found"_q, u"No handler"_q);

	if (res.isSSE) {
		QByteArray sseHeader =
			"HTTP/1.1 200 OK\r\n"
			"Content-Type: text/event-stream\r\n"
			"Cache-Control: no-cache\r\n"
			"Connection: keep-alive\r\n"
			"\r\n"
			": connected\n\n";

		socket->write(sseHeader);
		socket->flush();

		_sseClients.push_back(SseClient{
			.socket = socket,
			.principal = req.principal,
		});
	} else {
		sendResponse(socket, res);
	}
}

void Server::sendResponse(QTcpSocket *socket, const HttpResponse &res) {
	const auto statusText = HttpStatusText(res.status);
	QByteArray header =
		"HTTP/1.1 " + QByteArray::number(res.status) + " " + statusText.toUtf8() + "\r\n"
		"Content-Type: " + res.contentType.toUtf8() + "\r\n"
		"Content-Length: " + QByteArray::number(res.body.size()) + "\r\n"
		"Connection: close\r\n"
		"\r\n";

	socket->write(header);
	if (!res.body.isEmpty()) {
		socket->write(res.body);
	}
	socket->flush();
	socket->disconnectFromHost();
}

void Server::broadcastEvent(
		const QString &eventName,
		const QJsonObject &data,
		const SseFilter &filter) {
	if (_sseClients.empty()) {
		return;
	}

	QByteArray eventData;
	bool serialized = false;

	for (auto it = _sseClients.begin(); it != _sseClients.end();) {
		if (!it->socket
			|| it->socket->state() != QAbstractSocket::ConnectedState) {
			it = _sseClients.erase(it);
			continue;
		}
		if (!filter || filter(it->principal)) {
			if (!serialized) {
				const auto jsonBytes = QJsonDocument(data).toJson(
					QJsonDocument::Compact);
				eventData =
					"event: " + eventName.toUtf8() + "\n"
					"data: " + jsonBytes + "\n\n";
				serialized = true;
			}
			it->socket->write(eventData);
			it->socket->flush();
		}
		++it;
	}
}

void Server::disconnectProfile(const QString &profileId) {
	for (auto it = _sseClients.begin(); it != _sseClients.end();) {
		if (!it->socket) {
			it = _sseClients.erase(it);
		} else if (it->principal.profileId == profileId) {
			it->socket->disconnectFromHost();
			it = _sseClients.erase(it);
		} else {
			++it;
		}
	}
}

void Server::disconnectAllExceptAccount(const QString &activeAccountId) {
	for (auto it = _sseClients.begin(); it != _sseClients.end();) {
		if (!it->socket) {
			it = _sseClients.erase(it);
		} else if (activeAccountId.isEmpty()
			|| it->principal.accountId != activeAccountId) {
			it->socket->disconnectFromHost();
			it = _sseClients.erase(it);
		} else {
			++it;
		}
	}
}

void Server::sendSsePing() {
	if (_sseClients.empty()) {
		return;
	}
	const auto ping = ": ping\n\n";
	for (auto it = _sseClients.begin(); it != _sseClients.end();) {
		if (it->socket
			&& it->socket->state() == QAbstractSocket::ConnectedState) {
			it->socket->write(ping);
			it->socket->flush();
			++it;
		} else {
			it = _sseClients.erase(it);
		}
	}
}

} // namespace Agent
