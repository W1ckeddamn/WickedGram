/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_operation_journal.h"
#include "agent_bridge/agent_policy.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <iostream>

using namespace AgentBridge;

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

	QTemporaryDir dir;
	check(dir.isValid(), "Temporary dir created");
	if (!dir.isValid()) {
		return 1;
	}

	const auto journalPath = dir.path() + u"/operations.json"_q;
	const Principal p1{ u"p1"_q, u"10001"_q };
	const auto uuid1 = u"11111111-2222-4333-8444-555555555555"_q;
	const auto uuid2 = u"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"_q;
	const auto reqHash1 = CanonicalSendRequestHash(
		u"111"_q, u"document"_q, u"hello"_q, 0, u"C:/allowed/report.pdf"_q);
	const auto reqHashDiff = CanonicalSendRequestHash(
		u"111"_q, u"document"_q, u"different"_q, 0, u"C:/allowed/report.pdf"_q);

	qint64 nowMs = 1700000000000LL;

	// Test 1: Reserve, record SHA-256 & dispatched, complete with server_message_id, persist via QSaveFile
	{
		OperationJournal journal(journalPath, [&] { return nowMs; });
		check(journal.load(), "Initial empty journal loads");

		const auto res = journal.reserve({
			.clientRequestId = uuid1,
			.profileId = p1.profileId,
			.accountId = p1.accountId,
			.peerId = 111,
			.requestHash = reqHash1,
			.fileSha256 = u"abc123sha"_q,
			.operationId = u"op_1"_q,
			.state = OperationState::Queued,
			.dispatchPhase = DispatchPhase::BeforeDispatch,
			.createdAtMs = nowMs,
			.updatedAtMs = nowMs,
		});
		check(res.has_value(), "Reservation saved before dispatch");
		check(journal.updateFileSha256AndMarkDispatched(
			p1, uuid1, u"abc123sha"_q),
			"Updated SHA-256 and marked dispatched");
		check(journal.recordTerminal(
			p1, uuid1, OperationState::Succeeded, 98765),
			"Recorded terminal server_message_id");
	}

	// Test 2: No plaintext source_path/caption/tokens in journal file; replay after >10m & restart works
	{
		QFile raw(journalPath);
		check(raw.open(QIODevice::ReadOnly), "Journal file opens on disk");
		const auto bytes = raw.readAll();
		check(!bytes.contains("report.pdf")
			&& !bytes.contains("hello")
			&& !bytes.contains("wg_agent_"),
			"Journal stores no source_path, caption, or tokens");

		nowMs += 15 * 60 * 1000; // +15 minutes (beyond 10m in-memory read TTL, within 24h)
		OperationJournal reloaded(journalPath, [&] { return nowMs; });
		check(reloaded.load(), "Journal reloads after restart");

		const auto replay = reloaded.lookupOrCheckConflict(p1, uuid1, reqHash1);
		check(replay.has_value() && replay->has_value()
			&& (*replay)->operationId == u"op_1"_q
			&& (*replay)->serverMessageId == 98765
			&& (*replay)->state == OperationState::Succeeded,
			"Same UUID + same JSON returns original terminal record after 15m and restart");

		const auto conflict = reloaded.lookupOrCheckConflict(p1, uuid1, reqHashDiff);
		check(!conflict.has_value() && conflict.error().httpStatus == 409,
			"Same UUID + different JSON returns 409 conflict");

		// New UUID fixes new staged SHA-256
		const auto newKey = reloaded.lookupOrCheckConflict(p1, uuid2, reqHash1);
		check(newKey.has_value() && !newKey->has_value(),
			"New UUID is accepted for new send");
		check(reloaded.reserve({
			.clientRequestId = uuid2,
			.profileId = p1.profileId,
			.accountId = p1.accountId,
			.peerId = 111,
			.requestHash = reqHash1,
			.fileSha256 = u"newsha999"_q,
			.operationId = u"op_2"_q,
			.state = OperationState::Running,
			.dispatchPhase = DispatchPhase::Dispatched,
			.createdAtMs = nowMs,
			.updatedAtMs = nowMs,
		}).has_value(), "Reserved dispatched op_2 before simulated crash");
	}

	// Test 3: Crash recovery marks unfinished BeforeDispatch -> Cancelled, Dispatched -> Unknown
	{
		OperationJournal crashed(journalPath, [&] { return nowMs; });
		crashed.reserve({
			.clientRequestId = u"22222222-3333-4444-8555-666666666666"_q,
			.profileId = p1.profileId,
			.accountId = p1.accountId,
			.peerId = 111,
			.requestHash = reqHash1,
			.fileSha256 = QString(),
			.operationId = u"op_precrash"_q,
			.state = OperationState::Queued,
			.dispatchPhase = DispatchPhase::BeforeDispatch,
			.createdAtMs = nowMs,
			.updatedAtMs = nowMs,
		});

		OperationJournal recovered(journalPath, [&] { return nowMs; });
		check(recovered.load(), "Recovered journal loads");
		const auto recDispatched = recovered.findByOperationId(p1, u"op_2"_q);
		const auto recPre = recovered.findByOperationId(p1, u"op_precrash"_q);
		check(recDispatched.has_value()
			&& recDispatched->state == OperationState::Unknown
			&& recDispatched->errorCode == u"delivery_unknown"_q,
			"Unfinished dispatched write after crash becomes Unknown (delivery_unknown)");
		check(recPre.has_value()
			&& recPre->state == OperationState::Cancelled,
			"Unfinished BeforeDispatch reservation after crash becomes Cancelled");
	}

	// Test 4: 24h TTL expiration and 10,000 max keys limit
	{
		nowMs += OperationJournal::kTtlMs + 1;
		OperationJournal aged(journalPath, [&] { return nowMs; });
		check(aged.load(), "Aged journal loads");
		check(aged.size() == 0, "All entries older than 24h expired");

		// Unwritable journal path refuses before dispatch
		const auto badPath = dir.path() + u"/nonexistent_dir_as_file"_q;
		QFile blocker(badPath);
		check(blocker.open(QIODevice::WriteOnly), "Create blocker file");
		blocker.close();
		OperationJournal unwritable(badPath + u"/operations.json"_q, [&] { return nowMs; });
		const auto failSave = unwritable.reserve({
			.clientRequestId = uuid1,
			.profileId = p1.profileId,
			.accountId = p1.accountId,
			.peerId = 111,
			.requestHash = reqHash1,
			.operationId = u"op_fail"_q,
			.createdAtMs = nowMs,
			.updatedAtMs = nowMs,
		});
		check(!failSave.has_value(), "Failed journal write refuses before dispatch");

		// Max keys cap (10,000)
		OperationJournal capped(dir.path() + u"/capped.json"_q, [&] { return nowMs; });
		capped.setMaxEntriesForTests(3);
		for (auto i = 0; i < 3; ++i) {
			const auto uid = QString::asprintf("00000000-0000-4000-8000-%012d", i);
			check(capped.reserve({
				.clientRequestId = uid,
				.profileId = p1.profileId,
				.accountId = p1.accountId,
				.peerId = 111,
				.requestHash = reqHash1,
				.operationId = u"op_c"_q + QString::number(i),
				.createdAtMs = nowMs,
				.updatedAtMs = nowMs,
			}).has_value(), "Insert within journal cap");
		}
		const auto overCap = capped.lookupOrCheckConflict(
			p1, u"00000000-0000-4000-8000-000000000099"_q, reqHash1);
		check(!overCap.has_value() && overCap.error().code == u"journal_full"_q,
			"Exceeding max journal keys refuses before dispatch");
	}

	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}

	std::cout << "\nAll journal tests passed!" << std::endl;
	return 0;
}
