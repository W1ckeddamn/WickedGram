/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_operations.h"
#include "agent_bridge/agent_policy.h"
#include "agent_bridge/agent_server.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QEventLoop>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpSocket>
#include <iostream>

using namespace Agent;
using namespace AgentBridge;

namespace {

Profile makeProfile(
		const QString &id,
		const QString &accountId,
		const QString &token,
		uint64 peerId,
		QSet<ChatPermission> perms) {
	Profile p;
	p.id = id;
	p.name = "Profile " + id;
	p.accountId = accountId;
	p.tokenHash = HashToken(token);
	p.enabled = true;
	p.allowedChats.push_back({ peerId, perms });
	return p;
}

struct RawHttpReply {
	bool completed = false;
	int status = 0;
	QByteArray rawHeaders;
	QByteArray body;
	QJsonObject json;
};

RawHttpReply sendHttp(
		uint16 port,
		const QByteArray &method,
		const QByteArray &path,
		const QString &token,
		const QByteArray &body = {},
		bool dropAfterWrite = false) {
	RawHttpReply reply;
	QTcpSocket socket;
	QEventLoop loop;
	QTimer timer;
	timer.setSingleShot(true);
	QByteArray buffer;

	QObject::connect(&socket, &QTcpSocket::connected, [&] {
		QByteArray req = method + " " + path + " HTTP/1.1\r\n"
			"Host: 127.0.0.1\r\n"
			"Authorization: Bearer " + token.toUtf8() + "\r\n";
		if (!body.isEmpty()) {
			req += "Content-Type: application/json\r\n";
			req += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
		}
		req += "\r\n" + body;
		socket.write(req);
		socket.flush();
		if (dropAfterWrite) {
			socket.abort();
			loop.quit();
		}
	});
	QObject::connect(&socket, &QTcpSocket::readyRead, [&] {
		buffer.append(socket.readAll());
	});
	QObject::connect(&socket, &QTcpSocket::disconnected, [&] {
		reply.completed = true;
		loop.quit();
	});
	QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);

	timer.start(2500);
	socket.connectToHost(QHostAddress::LocalHost, port);
	loop.exec();

	if (socket.bytesAvailable() > 0) {
		buffer.append(socket.readAll());
	}
	const auto sep = buffer.indexOf("\r\n\r\n");
	if (sep != -1) {
		reply.rawHeaders = buffer.left(sep);
		reply.body = buffer.mid(sep + 4);
		const auto lineEnd = reply.rawHeaders.indexOf("\r\n");
		const auto statusLine = (lineEnd == -1)
			? reply.rawHeaders
			: reply.rawHeaders.left(lineEnd);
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

	const auto acc = u"10001"_q;

	// Test 1: Per-profile limit (8) and global limit (32)
	{
		qint64 nowMs = 1000000;
		OperationManager mgr([&] { return nowMs; });
		Policy policy;
		for (auto i = 1; i <= 5; ++i) {
			policy.addProfile(makeProfile(
				u"p"_q + QString::number(i),
				acc,
				u"tok"_q + QString::number(i),
				100 + i,
				{ ChatPermission::HistoryRead }));
		}

		// Create 8 for p1 -> ok; 9th -> busy
		QString firstOp;
		for (auto i = 0; i < 8; ++i) {
			auto res = mgr.create({
				.principal = { u"p1"_q, acc },
				.kind = OperationKind::HistoryRead,
				.peerId = 101,
				.requiredPermission = ChatPermission::HistoryRead,
			});
			check(res.has_value(), "Create op within profile limit 8");
			if (i == 0 && res) {
				firstOp = *res;
			}
		}
		const auto ninth = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::HistoryRead,
			.peerId = 101,
			.requiredPermission = ChatPermission::HistoryRead,
		});
		check(!ninth.has_value() && ninth.error().code == u"busy"_q,
			"9th operation for same profile rejected as busy");

		// Fill p2, p3, p4 to reach 32 total active
		for (auto pIdx = 2; pIdx <= 4; ++pIdx) {
			for (auto i = 0; i < 8; ++i) {
				const auto res = mgr.create({
					.principal = { u"p"_q + QString::number(pIdx), acc },
					.kind = OperationKind::HistoryRead,
					.peerId = uint64(100 + pIdx),
					.requiredPermission = ChatPermission::HistoryRead,
				});
				check(res.has_value(), "Fill up to global active limit 32");
			}
		}
		check(mgr.totalActiveCount() == 32, "Total active count equals 32");

		const auto thirtyThird = mgr.create({
			.principal = { u"p5"_q, acc },
			.kind = OperationKind::HistoryRead,
			.peerId = 105,
			.requiredPermission = ChatPermission::HistoryRead,
		});
		check(!thirtyThird.has_value() && thirtyThird.error().code == u"busy"_q,
			"33rd global operation rejected as busy");

		// Completing one frees both profile and global slot
		QJsonObject payload;
		payload[u"ok"_q] = true;
		check(mgr.complete(firstOp, payload), "Completing op frees slot");
		check(mgr.activeCountForProfile(u"p1"_q) == 7, "Profile active count dropped to 7");
		const auto replacement = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::HistoryRead,
			.peerId = 101,
			.requiredPermission = ChatPermission::HistoryRead,
		});
		check(replacement.has_value(), "New op allowed after completion");
	}

	// Test 2: Foreign ID -> NotFound, and ACL re-checked on snapshot (revoke hides old result)
	{
		qint64 nowMs = 2000000;
		OperationManager mgr([&] { return nowMs; });
		Policy policy;
		policy.addProfile(makeProfile(
			u"p1"_q, acc, u"t1"_q, 111, { ChatPermission::HistoryRead }));
		policy.addProfile(makeProfile(
			u"p2"_q, acc, u"t2"_q, 222, { ChatPermission::HistoryRead }));

		const auto opId = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::HistoryRead,
			.peerId = 111,
			.requiredPermission = ChatPermission::HistoryRead,
		});
		check(opId.has_value(), "Created op for p1");
		QJsonObject result;
		result[u"messages"_q] = QJsonArray{ u"secret"_q };
		check(mgr.complete(*opId, result), "Completed op for p1");

		const auto foreignSnap = mgr.snapshot(
			{ u"p2"_q, acc }, *opId, policy, acc);
		check(!foreignSnap.has_value()
			&& foreignSnap.error() == OperationLookupError::NotFound,
			"Foreign profile snapshot returns NotFound");

		const auto ownSnap = mgr.snapshot(
			{ u"p1"_q, acc }, *opId, policy, acc);
		check(ownSnap.has_value() && ownSnap->state == OperationState::Succeeded,
			"Owner sees succeeded result before revoke");

		// Revoke chat access on p1 -> snapshot must not return old result
		auto revokedProfile = *policy.profileById(u"p1"_q);
		revokedProfile.allowedChats.clear();
		policy.updateProfile(u"p1"_q, revokedProfile);
		const auto afterRevoke = mgr.snapshot(
			{ u"p1"_q, acc }, *opId, policy, acc);
		check(!afterRevoke.has_value()
			&& afterRevoke.error() == OperationLookupError::NotFound,
			"Revoked chat ACL blocks returning cached operation result");
	}

	// Test 3: Read timeout (30s) & 10-minute read payload TTL via injectable clock
	{
		qint64 nowMs = 3000000;
		OperationManager mgr([&] { return nowMs; });
		Policy policy;
		policy.addProfile(makeProfile(
			u"p1"_q, acc, u"t1"_q, 111, { ChatPermission::HistoryRead }));

		auto cancelCalled = false;
		const auto opTimeout = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::HistoryRead,
			.peerId = 111,
			.requiredPermission = ChatPermission::HistoryRead,
			.onCancel = [&] { cancelCalled = true; },
		});
		check(opTimeout.has_value(), "Created timed op");
		check(mgr.markRunning(*opTimeout, DispatchPhase::Dispatched), "Marked running");

		nowMs += OperationManager::kReadTimeoutMs + 1;
		const auto snapTimedOut = mgr.snapshot({ u"p1"_q, acc }, *opTimeout, policy, acc);
		check(snapTimedOut.has_value()
			&& snapTimedOut->state == OperationState::Failed
			&& snapTimedOut->error.has_value()
			&& snapTimedOut->error->code == u"timeout"_q
			&& cancelCalled,
			"Read operation times out after 30s and invokes cancel callback");

		// 10-minute TTL expires terminal read operation
		nowMs += OperationManager::kReadPayloadTtlMs + 1;
		const auto snapExpired = mgr.snapshot({ u"p1"_q, acc }, *opTimeout, policy, acc);
		check(!snapExpired.has_value()
			&& snapExpired.error() == OperationLookupError::NotFound,
			"Expired read operation returns NotFound after 10 minutes");
	}

	// Test 4: Cancel before dispatch vs after dispatch for write, and session deactivation
	{
		qint64 nowMs = 4000000;
		OperationManager mgr([&] { return nowMs; });
		Policy policy;
		policy.addProfile(makeProfile(
			u"p1"_q, acc, u"t1"_q, 111,
			{ ChatPermission::HistoryRead, ChatPermission::MessagesSend, ChatPermission::FilesSend }));

		const auto writeBefore = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::FileSend,
			.peerId = 111,
			.requiredPermission = ChatPermission::FilesSend,
		});
		const auto writeAfter = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::FileSend,
			.peerId = 111,
			.requiredPermission = ChatPermission::FilesSend,
		});
		check(writeBefore.has_value() && writeAfter.has_value(), "Created two write ops");
		check(mgr.markRunning(*writeAfter, DispatchPhase::Dispatched),
			"Second write marked dispatched");

		const auto c1 = mgr.cancel({ u"p1"_q, acc }, *writeBefore, policy, acc);
		check(c1.has_value() && c1->state == OperationState::Cancelled,
			"Cancel before dispatch produces Cancelled");
		check(!mgr.isActive(*writeBefore),
			"Cancelled before-dispatch write will not dispatch");

		const auto c2 = mgr.cancel({ u"p1"_q, acc }, *writeAfter, policy, acc);
		check(c2.has_value()
			&& c2->state == OperationState::Unknown
			&& c2->error.has_value()
			&& c2->error->code == u"delivery_unknown"_q,
			"Cancel after dispatch for write produces Unknown delivery_unknown");

		// Account deactivation / session switch
		const auto readOp = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::HistoryRead,
			.peerId = 111,
			.requiredPermission = ChatPermission::HistoryRead,
		});
		const auto writeQueued = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::FileSend,
			.peerId = 111,
			.requiredPermission = ChatPermission::FilesSend,
		});
		const auto writeDispatched = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::FileSend,
			.peerId = 111,
			.requiredPermission = ChatPermission::FilesSend,
		});
		check(mgr.markRunning(*writeDispatched, DispatchPhase::Dispatched),
			"Marked writeDispatched");

		mgr.onAccountDeactivated(acc);

		// Reactivate same account to inspect resulting states
		const auto snapRead = mgr.snapshot({ u"p1"_q, acc }, *readOp, policy, acc);
		const auto snapWQ = mgr.snapshot({ u"p1"_q, acc }, *writeQueued, policy, acc);
		const auto snapWD = mgr.snapshot({ u"p1"_q, acc }, *writeDispatched, policy, acc);
		check(snapRead.has_value() && snapRead->state == OperationState::Cancelled,
			"Deactivating account cancels active read");
		check(snapWQ.has_value() && snapWQ->state == OperationState::Cancelled,
			"Deactivating account cancels un-dispatched write");
		check(snapWD.has_value() && snapWD->state == OperationState::Unknown,
			"Deactivating account marks dispatched write as Unknown");
	}

	// Test 5: Result > 4 MiB fails with result_too_large without truncation
	{
		qint64 nowMs = 5000000;
		OperationManager mgr([&] { return nowMs; });
		Policy policy;
		policy.addProfile(makeProfile(
			u"p1"_q, acc, u"t1"_q, 111, { ChatPermission::HistoryRead }));

		const auto opId = mgr.create({
			.principal = { u"p1"_q, acc },
			.kind = OperationKind::HistoryRead,
			.peerId = 111,
			.requiredPermission = ChatPermission::HistoryRead,
		});
		check(opId.has_value(), "Created op for 4 MiB check");

		QJsonObject huge;
		huge[u"blob"_q] = QString(OperationManager::kMaxResultJsonBytes + 1024, QLatin1Char('A'));
		check(!mgr.complete(*opId, huge),
			"Oversized result > 4 MiB fails instead of succeeding/truncating");

		const auto snap = mgr.snapshot({ u"p1"_q, acc }, *opId, policy, acc);
		check(snap.has_value()
			&& snap->state == OperationState::Failed
			&& snap->error.has_value()
			&& snap->error->code == u"result_too_large"_q
			&& snap->result.isEmpty(),
			"Oversized op reports result_too_large with empty result");
	}

	// Test 6: Real QTcpServer v2 envelopes, 202/200/429/404, and HTTP disconnect resilience
	{
		qint64 nowMs = 6000000;
		OperationManager mgr([&] { return nowMs; });
		Policy policy;
		const auto tok1 = u"wg_agent_v2_test_1"_q;
		const auto tok2 = u"wg_agent_v2_test_2"_q;
		policy.addProfile(makeProfile(
			u"p1"_q, acc, tok1, 111, { ChatPermission::HistoryRead }));
		policy.addProfile(makeProfile(
			u"p2"_q, acc, tok2, 222, { ChatPermission::HistoryRead }));

		Server server(
			[&](const HttpRequest &req) -> HttpResponse {
				if (req.path == u"/api/v2/capabilities"_q && req.method == u"GET"_q) {
					QJsonObject res;
					res[u"status"_q] = u"ok"_q;
					res[u"api_version"_q] = 2;
					res[u"profile_id"_q] = req.principal.profileId;
					res[u"account_id"_q] = req.principal.accountId;
					return HttpResponse::Json(200, res);
				}
				if (req.path == u"/api/v2/test_op"_q && req.method == u"POST"_q) {
					auto created = mgr.create({
						.principal = req.principal,
						.kind = OperationKind::FileSend,
						.peerId = 111,
						.requiredPermission = ChatPermission::HistoryRead,
					});
					if (!created) {
						return HttpResponse::Error(429, created.error().code, created.error().message);
					}
					mgr.markRunning(*created, DispatchPhase::Dispatched);
					QJsonObject res;
					res[u"status"_q] = u"ok"_q;
					res[u"operation_id"_q] = *created;
					res[u"state"_q] = u"running"_q;
					return HttpResponse::Json(202, res);
				}
				if (req.path.startsWith(u"/api/v2/operations/"_q)) {
					const auto rest = req.path.mid(19);
					if (rest.endsWith(u"/cancel"_q) && req.method == u"POST"_q) {
						const auto id = rest.left(rest.size() - 7);
						const auto c = mgr.cancel(req.principal, id, policy, acc);
						if (!c) {
							return HttpResponse::Error(404, u"not_found"_q, u"Operation not found"_q);
						}
						return HttpResponse::Json(200, c->toJson());
					}
					if (req.method == u"GET"_q) {
						const auto snap = mgr.snapshot(req.principal, rest, policy, acc);
						if (!snap) {
							return HttpResponse::Error(404, u"not_found"_q, u"Operation not found"_q);
						}
						return HttpResponse::Json(200, snap->toJson());
					}
				}
				return HttpResponse::Error(404, u"not_found"_q, u"Not found"_q);
			},
			[&](const QString &tokenHash) {
				return policy.resolvePrincipal(tokenHash, acc);
			});

		check(server.start(0), "v2 test server started");
		const auto port = server.port();

		const auto cap = sendHttp(port, "GET", "/api/v2/capabilities", tok1);
		check(cap.status == 200 && cap.json.value(u"api_version"_q).toInt() == 2,
			"GET /api/v2/capabilities returns 200");

		const auto created = sendHttp(port, "POST", "/api/v2/test_op", tok1, "{}");
		check(created.status == 202
			&& !created.json.value(u"operation_id"_q).toString().isEmpty(),
			"POST operation creation returns 202 Accepted");
		const auto opId = created.json.value(u"operation_id"_q).toString();

		// HTTP disconnect does not cancel accepted operation
		sendHttp(port, "GET", ("/api/v2/operations/" + opId).toUtf8(), tok1, {}, true);
		check(mgr.isActive(opId), "HTTP client disconnect does not cancel live operation");

		const auto foreignGet = sendHttp(
			port, "GET", ("/api/v2/operations/" + opId).toUtf8(), tok2);
		check(foreignGet.status == 404, "Foreign GET operation returns 404");

		const auto cancelReply = sendHttp(
			port, "POST", ("/api/v2/operations/" + opId + "/cancel").toUtf8(), tok1, "{}");
		check(cancelReply.status == 200
			&& cancelReply.json.value(u"state"_q).toString() == u"unknown"_q,
			"Cancel dispatched write over HTTP returns 200 with state=unknown");

		server.stop();
	}

	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}

	std::cout << "\nAll operation tests passed!" << std::endl;
	return 0;
}
