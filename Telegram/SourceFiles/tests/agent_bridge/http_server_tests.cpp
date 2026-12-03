/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/W1ckeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_server.h"
#include "agent_bridge/agent_policy.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpSocket>
#include <iostream>

using namespace Agent;
using namespace AgentBridge;

namespace {

struct RawHttpReply {
	bool connected = false;
	bool completed = false;
	int status = 0;
	QByteArray rawHeaders;
	QByteArray body;
	QJsonObject json;
};

RawHttpReply sendRawRequest(uint16 port, const QByteArray &rawRequest, int waitMs = 3000) {
	RawHttpReply reply;
	QTcpSocket socket;
	QEventLoop loop;
	QTimer timeout;
	timeout.setSingleShot(true);

	QByteArray buffer;
	QObject::connect(&socket, &QTcpSocket::connected, [&] {
		reply.connected = true;
		if (!rawRequest.isEmpty()) {
			socket.write(rawRequest);
			socket.flush();
		}
	});
	QObject::connect(&socket, &QTcpSocket::readyRead, [&] {
		buffer.append(socket.readAll());
	});
	QObject::connect(&socket, &QTcpSocket::disconnected, [&] {
		reply.completed = true;
		loop.quit();
	});
	QObject::connect(&timeout, &QTimer::timeout, [&] {
		loop.quit();
	});

	timeout.start(waitMs);
	socket.connectToHost(QHostAddress::LocalHost, port);
	loop.exec();

	if (socket.bytesAvailable() > 0) {
		buffer.append(socket.readAll());
	}

	const auto sep = buffer.indexOf("\r\n\r\n");
	if (sep != -1) {
		reply.rawHeaders = buffer.left(sep);
		reply.body = buffer.mid(sep + 4);
		const auto firstLineEnd = reply.rawHeaders.indexOf("\r\n");
		const auto statusLine = (firstLineEnd == -1)
			? reply.rawHeaders
			: reply.rawHeaders.left(firstLineEnd);
		const auto parts = statusLine.split(' ');
		if (parts.size() >= 2) {
			reply.status = parts[1].toInt();
		}
		const auto doc = QJsonDocument::fromJson(reply.body);
		if (doc.isObject()) {
			reply.json = doc.object();
		}
	}
	return reply;
}

QByteArray makeHttpRequest(
		const QByteArray &method,
		const QByteArray &path,
		const QByteArray &extraHeaders = {},
		const QByteArray &body = {}) {
	QByteArray req = method + " " + path + " HTTP/1.1\r\n"
		"Host: 127.0.0.1\r\n";
	if (!extraHeaders.isEmpty()) {
		req += extraHeaders;
	}
	if (!body.isEmpty()) {
		req += "Content-Type: application/json\r\n";
		req += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
	}
	req += "\r\n";
	req += body;
	return req;
}

} // namespace

int main(int argc, char *argv[]) {
	QCoreApplication app(argc, argv);

	auto failures = 0;
	const auto check = [&](bool ok, const char *name) {
		if (!ok) {
			std::cerr << "FAIL: " << name << std::endl;
			++failures;
		} else {
			std::cout << "PASS: " << name << std::endl;
		}
	};

	const auto token1 = u"wg_agent_http_test_1"_q;
	const auto token2 = u"wg_agent_http_test_2"_q;
	const auto disabledToken = u"wg_agent_http_disabled"_q;
	const auto otherAccountToken = u"wg_agent_http_other_acc"_q;
	const auto activeAccountId = u"10001"_q;

	Policy policy;
	{
		Profile p1;
		p1.id = u"p1"_q;
		p1.name = u"Profile 1"_q;
		p1.accountId = activeAccountId;
		p1.tokenHash = HashToken(token1);
		p1.enabled = true;
		p1.allowedChats.push_back({111ULL, {ChatPermission::HistoryRead}});
		policy.addProfile(std::move(p1));

		Profile p2;
		p2.id = u"p2"_q;
		p2.name = u"Profile 2"_q;
		p2.accountId = activeAccountId;
		p2.tokenHash = HashToken(token2);
		p2.enabled = true;
		p2.allowedChats.push_back({222ULL, {ChatPermission::HistoryRead}});
		policy.addProfile(std::move(p2));

		Profile pDis;
		pDis.id = u"p_dis"_q;
		pDis.name = u"Disabled"_q;
		pDis.accountId = activeAccountId;
		pDis.tokenHash = HashToken(disabledToken);
		pDis.enabled = false;
		policy.addProfile(std::move(pDis));

		Profile pOther;
		pOther.id = u"p_other"_q;
		pOther.name = u"Other Account"_q;
		pOther.accountId = u"99999"_q;
		pOther.tokenHash = HashToken(otherAccountToken);
		pOther.enabled = true;
		policy.addProfile(std::move(pOther));
	}

	Server server(
		[&](const HttpRequest &req) -> HttpResponse {
			if (req.path == u"/api/events"_q) {
				return HttpResponse::SSE();
			}
			if (req.path == u"/api/status"_q) {
				QJsonObject res;
				res[u"status"_q] = u"ok"_q;
				res[u"profile_id"_q] = req.principal.profileId;
				res[u"account_id"_q] = req.principal.accountId;
				return HttpResponse::Json(200, res);
			}
			if (req.path == u"/api/echo"_q && req.method == u"POST"_q) {
				QJsonObject res;
				res[u"status"_q] = u"ok"_q;
				res[u"keys"_q] = int(req.body.keys().size());
				return HttpResponse::Json(200, res);
			}
			return HttpResponse::Error(404, u"not_found"_q, u"Not found"_q);
		},
		[&](const QString &tokenHash) {
			return policy.resolvePrincipal(tokenHash, activeAccountId);
		});

	check(server.start(0), "Server starts on ephemeral loopback port");
	const auto port = server.port();
	check(port > 0, "Ephemeral port assigned");

	// 1. Missing token -> 401
	{
		const auto r = sendRawRequest(port, makeHttpRequest("GET", "/api/status"));
		check(r.completed && r.status == 401, "Missing Bearer token returns 401");
		check(!r.rawHeaders.contains("Access-Control-Allow-Origin"),
			"No wildcard CORS header on error");
	}

	// 2. Query-token bypass rejected -> 401
	{
		const auto path = QByteArray("/api/status?token=") + token1.toUtf8();
		const auto r = sendRawRequest(port, makeHttpRequest("GET", path));
		check(r.completed && r.status == 401, "Query-token bypass rejected with 401");
		check(!r.body.contains(token1.toUtf8()), "Secret not leaked in 401 body");
	}

	// 3. Valid Bearer token -> 200 without CORS wildcard or secrets
	{
		const auto auth = "Authorization: Bearer " + token1.toUtf8() + "\r\n";
		const auto r = sendRawRequest(port, makeHttpRequest("GET", "/api/status", auth));
		check(r.completed && r.status == 200, "Valid Bearer token returns 200");
		check(r.json.value(u"profile_id"_q).toString() == u"p1"_q,
			"Principal bound to profile p1");
		check(!r.rawHeaders.contains("Access-Control-Allow-Origin"),
			"No wildcard CORS header on 200");
		check(!r.body.contains(token1.toUtf8())
			&& !r.body.contains(HashToken(token1).toUtf8()),
			"No token or hash leaked in response");
	}

	// 4. Origin header rejected -> 403
	{
		const auto headers =
			"Authorization: Bearer " + token1.toUtf8() + "\r\n"
			"Origin: https://evil.example\r\n";
		const auto r = sendRawRequest(port, makeHttpRequest("GET", "/api/status", headers));
		check(r.completed && r.status == 403
			&& r.json.value(u"code"_q).toString() == u"origin_rejected"_q,
			"Browser Origin header rejected with 403");
	}

	// 5. Disabled profile and inactive account
	{
		const auto authDis = "Authorization: Bearer " + disabledToken.toUtf8() + "\r\n";
		const auto rDis = sendRawRequest(port, makeHttpRequest("GET", "/api/status", authDis));
		check(rDis.status == 403
			&& rDis.json.value(u"code"_q).toString() == u"profile_disabled"_q,
			"Disabled profile returns 403 profile_disabled");

		const auto authOther = "Authorization: Bearer " + otherAccountToken.toUtf8() + "\r\n";
		const auto rOther = sendRawRequest(port, makeHttpRequest("GET", "/api/status", authOther));
		check(rOther.status == 403
			&& rOther.json.value(u"code"_q).toString() == u"account_inactive"_q,
			"Inactive account profile returns 403 account_inactive");
	}

	// 6. Malformed HTTP, ambiguous Content-Length, Transfer-Encoding
	{
		const auto badLine = sendRawRequest(port, "BAD_REQUEST_LINE\r\n\r\n");
		check(badLine.status == 400, "Malformed request line returns 400");

		const auto dupCl =
			"POST /api/echo HTTP/1.1\r\n"
			"Authorization: Bearer " + token1.toUtf8() + "\r\n"
			"Content-Length: 2\r\n"
			"Content-Length: 2\r\n"
			"\r\n{}";
		const auto rDup = sendRawRequest(port, dupCl);
		check(rDup.status == 400, "Duplicate Content-Length rejected with 400");

		const auto chunked =
			"POST /api/echo HTTP/1.1\r\n"
			"Authorization: Bearer " + token1.toUtf8() + "\r\n"
			"Transfer-Encoding: chunked\r\n"
			"\r\n0\r\n\r\n";
		const auto rChunked = sendRawRequest(port, chunked);
		check(rChunked.status == 400, "Chunked Transfer-Encoding rejected with 400");
	}

	// 7. Size limits: 16 KiB headers & 64 KiB body
	{
		const QByteArray bigHeaderVal(Server::kMaxHeaderBytes + 64, 'a');
		const auto bigHdrReq = makeHttpRequest(
			"GET",
			"/api/status",
			"Authorization: Bearer " + token1.toUtf8() + "\r\n"
			"X-Large: " + bigHeaderVal + "\r\n");
		const auto rHdr = sendRawRequest(port, bigHdrReq);
		check(rHdr.status == 431, "Headers > 16 KiB rejected with 431");

		const QByteArray bigBody(Server::kMaxBodyBytes + 64, 'x');
		const auto bigBodyReq = makeHttpRequest(
			"POST",
			"/api/echo",
			"Authorization: Bearer " + token1.toUtf8() + "\r\n",
			bigBody);
		const auto rBody = sendRawRequest(port, bigBodyReq);
		check(rBody.status == 413, "Body > 64 KiB rejected with 413");
	}

	// 8. Malformed JSON and non-object JSON rejected -> 400
	{
		const auto auth = "Authorization: Bearer " + token1.toUtf8() + "\r\n";
		const auto rBadJson = sendRawRequest(
			port,
			makeHttpRequest("POST", "/api/echo", auth, "{broken"));
		check(rBadJson.status == 400
			&& rBadJson.json.value(u"code"_q).toString() == u"invalid_json"_q,
			"Malformed JSON returns 400");

		const auto rArrayJson = sendRawRequest(
			port,
			makeHttpRequest("POST", "/api/echo", auth, "[1,2,3]"));
		check(rArrayJson.status == 400
			&& rArrayJson.json.value(u"code"_q).toString() == u"invalid_json"_q,
			"Non-object JSON returns 400");
	}

	// 9. Request assembly timeout -> 408
	{
		server.setRequestTimeoutMs(120);
		const auto rTimeout = sendRawRequest(
			port,
			"GET /api/status HTTP/1.1\r\nHost: 127.0.0.1\r\n",
			2000);
		check(rTimeout.completed && rTimeout.status == 408
			&& rTimeout.json.value(u"code"_q).toString() == u"timeout"_q,
			"Incomplete request times out with 408");
		server.setRequestTimeoutMs(Server::kDefaultRequestTimeoutMs);
	}

	// 10. SSE principal binding, filtering before serialization, and disconnect on revoke
	{
		QTcpSocket sse1;
		QTcpSocket sse2;
		QByteArray buf1;
		QByteArray buf2;

		const auto connectSse = [&](QTcpSocket &sock, const QString &tok, QByteArray &buf) {
			QEventLoop loop;
			QTimer timer;
			timer.setSingleShot(true);
			QObject::connect(&sock, &QTcpSocket::connected, [&] {
				sock.write(makeHttpRequest(
					"GET",
					"/api/events",
					"Authorization: Bearer " + tok.toUtf8() + "\r\n"));
				sock.flush();
			});
			QObject::connect(&sock, &QTcpSocket::readyRead, [&] {
				buf.append(sock.readAll());
				if (buf.contains(": connected\n\n")) {
					loop.quit();
				}
			});
			QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
			timer.start(2000);
			sock.connectToHost(QHostAddress::LocalHost, port);
			loop.exec();
		};

		connectSse(sse1, token1, buf1);
		connectSse(sse2, token2, buf2);
		check(buf1.contains(": connected") && buf2.contains(": connected"),
			"Both SSE clients connected");
		check(server.sseClientCount() == 2, "Server tracks 2 SSE clients");
		check(!buf1.contains("Access-Control-Allow-Origin"),
			"SSE response omits wildcard CORS");

		buf1.clear();
		buf2.clear();

		QJsonObject evt;
		evt[u"chat_id"_q] = u"111"_q;
		evt[u"text"_q] = u"secret for chat 111"_q;
		server.broadcastEvent(u"message"_q, evt, [&](const Principal &p) {
			return policy.authorize(p, 111ULL, ChatPermission::HistoryRead);
		});

		QEventLoop waitEvt;
		QTimer::singleShot(150, &waitEvt, &QEventLoop::quit);
		waitEvt.exec();

		if (sse1.bytesAvailable() > 0) buf1.append(sse1.readAll());
		if (sse2.bytesAvailable() > 0) buf2.append(sse2.readAll());

		check(buf1.contains("secret for chat 111"),
			"Authorized SSE subscriber receives event");
		check(!buf2.contains("secret for chat 111") && buf2.isEmpty(),
			"Unauthorized SSE subscriber never receives foreign chat event");

		server.disconnectProfile(u"p1"_q);
		QEventLoop waitClose;
		QTimer::singleShot(150, &waitClose, &QEventLoop::quit);
		waitClose.exec();

		check(sse1.state() != QAbstractSocket::ConnectedState,
			"Revoked profile SSE socket disconnected");
		check(sse2.state() == QAbstractSocket::ConnectedState,
			"Other profile SSE socket remains connected");
		check(server.sseClientCount() == 1, "Only 1 SSE client remains");

		sse2.disconnectFromHost();
	}

	server.stop();

	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}

	std::cout << "\nAll HTTP server tests passed!" << std::endl;
	return 0;
}
