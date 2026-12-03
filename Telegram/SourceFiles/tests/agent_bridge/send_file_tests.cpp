/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_files.h"
#include "agent_bridge/agent_operation_journal.h"
#include "agent_bridge/agent_operations.h"
#include "agent_bridge/agent_policy.h"
#include "storage/storage_agent_files.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <iostream>

using namespace AgentBridge;
using namespace Storage;

namespace {

bool WriteBytes(const QString &path, const QByteArray &data) {
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return false;
	}
	return f.write(data) == data.size() && f.flush();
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

	QTemporaryDir temp;
	check(temp.isValid(), "Temporary dir created");
	if (!temp.isValid()) {
		return 1;
	}

	const auto rootDir = temp.path() + u"/allowed"_q;
	const auto stagingDir = temp.path() + u"/staging"_q;
	const auto journalPath = temp.path() + u"/operations.json"_q;
	QDir().mkpath(rootDir);

	const auto acc = u"10001"_q;
	const Principal pReadOnly{ u"p_ro"_q, acc };
	const Principal pSender{ u"p_send"_q, acc };

	Policy policy;
	{
		Profile ro;
		ro.id = u"p_ro"_q;
		ro.accountId = acc;
		ro.tokenHash = HashToken(u"t_ro"_q);
		ro.enabled = true;
		ro.allowedChats.push_back({ 111, { ChatPermission::HistoryRead, ChatPermission::MessagesSend } });
		ro.uploadRoots = { rootDir };
		policy.addProfile(ro);

		Profile sender;
		sender.id = u"p_send"_q;
		sender.accountId = acc;
		sender.tokenHash = HashToken(u"t_send"_q);
		sender.enabled = true;
		sender.allowedChats.push_back({ 111, { ChatPermission::HistoryRead, ChatPermission::MessagesSend, ChatPermission::FilesSend } });
		sender.uploadRoots = { rootDir };
		policy.addProfile(sender);
	}

	// Test 1: FilesSend permission required; UUID format validated
	{
		check(!policy.authorize(pReadOnly, 111, ChatPermission::FilesSend),
			"FilesSend denied without FilesSend permission");
		check(policy.authorize(pSender, 111, ChatPermission::FilesSend),
			"FilesSend allowed when both MessagesSend and FilesSend granted");
		check(IsValidUuid(u"11111111-2222-4333-8444-555555555555"_q),
			"Valid UUID accepted");
		check(!IsValidUuid(u"not-a-uuid"_q), "Invalid UUID rejected");
	}

	// Test 2: Source swapped after staging -> staged bytes remain immutable & match original SHA-256
	{
		const auto sourcePath = rootDir + u"/doc.txt"_q;
		const QByteArray originalBytes("ORIGINAL_STAGED_PAYLOAD_BYTES");
		const QByteArray swappedBytes("TAMPERED_AFTER_STAGING_BYTES");
		const auto expectedSha = QString::fromLatin1(
			QCryptographicHash::hash(originalBytes, QCryptographicHash::Sha256).toHex());

		check(WriteBytes(sourcePath, originalBytes), "Created source fixture");
		qint64 nowMs = 1700000000000LL;
		AgentFileStaging staging(stagingDir, [&] { return nowMs; });
		OperationManager operations([&] { return nowMs; });
		OperationJournal journal(journalPath, [&] { return nowMs; });
		journal.load();

		const auto staged = staging.stageUploadSource(
			pSender.profileId, sourcePath, { rootDir });
		check(staged.has_value() && staged->sha256 == expectedSha,
			"Staged copy captured original SHA-256");

		// Overwrite & then delete original source after staging
		check(WriteBytes(sourcePath, swappedBytes), "Overwrote source after staging");

		if (staged) {
			QFile stagedFile(staged->stagedPath);
			check(stagedFile.open(QIODevice::ReadOnly), "Opened staged copy");
			const auto actualStagedBytes = stagedFile.readAll();
			check(actualStagedBytes == originalBytes,
				"Staged bytes remain immutable despite source modification");
			stagedFile.close();

			check(QFile::remove(sourcePath), "Deleted source file before replay");

			const auto reqHash = CanonicalSendRequestHash(
				u"111"_q, u"document"_q, u"caption"_q, 42, sourcePath);
			const auto uuid = u"aaaaaaaa-1111-4222-8333-444444444444"_q;
			const auto opId = operations.create({
				.principal = pSender,
				.kind = OperationKind::FileSend,
				.peerId = 111,
				.requiredPermission = ChatPermission::FilesSend,
			});
			check(opId.has_value(), "Created send operation");
			if (opId) {
				check(journal.reserve({
					.clientRequestId = uuid,
					.profileId = pSender.profileId,
					.accountId = pSender.accountId,
					.peerId = 111,
					.requestHash = reqHash,
					.fileSha256 = staged->sha256,
					.operationId = *opId,
					.state = OperationState::Queued,
					.dispatchPhase = DispatchPhase::BeforeDispatch,
					.createdAtMs = nowMs,
					.updatedAtMs = nowMs,
				}).has_value(), "Reserved in journal");
				operations.markRunning(*opId, DispatchPhase::Dispatched);
				journal.updateFileSha256AndMarkDispatched(pSender, uuid, staged->sha256);

				// Upload without server_message_id (0) MUST NOT succeed
				check(!CompleteSendOperation(
					operations, journal, staging, *opId, pSender, uuid, staged->stagedPath, 0),
					"Zero server message_id cannot complete send as succeeded");

				// Valid positive server_message_id marks succeeded & records server_message_id
				check(CompleteSendOperation(
					operations, journal, staging, *opId, pSender, uuid, staged->stagedPath, 55501),
					"Positive server message_id completes send as succeeded");

				const auto snap = operations.snapshot(pSender, *opId, policy, acc);
				check(snap.has_value()
					&& snap->state == OperationState::Succeeded
					&& snap->result.value(u"server_message_id"_q).toInteger() == 55501
					&& snap->result.value(u"accepted_by_telegram"_q).toBool() == true,
					"Terminal send result includes server_message_id and accepted_by_telegram");

				// Replay after source deletion does not fail or resend
				const auto replay = journal.lookupOrCheckConflict(pSender, uuid, reqHash);
				check(replay.has_value() && replay->has_value()
					&& (*replay)->operationId == *opId
					&& (*replay)->serverMessageId == 55501,
					"Idempotent replay succeeds after source deletion");
			}
		}
	}

	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}

	std::cout << "\nAll send-file tests passed!" << std::endl;
	return 0;
}
