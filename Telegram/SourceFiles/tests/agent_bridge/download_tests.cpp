/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_files.h"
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

	const auto stagingDir = temp.path() + u"/staging"_q;
	const auto sourceFile = temp.path() + u"/user_source.txt"_q;
	check(WriteBytes(sourceFile, QByteArray("keep-user-file")),
		"Created unrelated user file");

	qint64 nowMs = 1700000000000LL;
	AgentFileStaging staging(stagingDir, [&] { return nowMs; });
	OperationManager operations([&] { return nowMs; });

	const auto acc = u"10001"_q;
	const Principal p1{ u"p1"_q, acc };
	Policy policy;
	{
		Profile prof;
		prof.id = u"p1"_q;
		prof.accountId = acc;
		prof.tokenHash = HashToken(u"t1"_q);
		prof.enabled = true;
		prof.allowedChats.push_back({
			111,
			{ ChatPermission::HistoryRead, ChatPermission::AttachmentsRead },
		});
		policy.addProfile(prof);
	}

	// Test 1: Eligibility checks (protected / view-once / unsupported / missing / size > 50 MiB)
	{
		const auto prot = ValidateDownloadMedia({
			.exists = true,
			.mediaMatchesKind = true,
			.protectedContent = true,
			.expectedSize = 1024,
		});
		check(!prot.has_value() && prot.error().code == u"protected_content"_q,
			"Protected content rejected");

		const auto viewOnce = ValidateDownloadMedia({
			.exists = true,
			.mediaMatchesKind = true,
			.viewOnce = true,
			.expectedSize = 1024,
		});
		check(!viewOnce.has_value() && viewOnce.error().code == u"protected_content"_q,
			"View-once / self-destruct media rejected");

		const auto missing = ValidateDownloadMedia({
			.exists = false,
		});
		check(!missing.has_value() && missing.error().code == u"not_found"_q,
			"Unknown message rejected");

		const auto wrongMedia = ValidateDownloadMedia({
			.exists = true,
			.mediaMatchesKind = false,
		});
		check(!wrongMedia.has_value() && wrongMedia.error().code == u"unsupported_media"_q,
			"Mismatched / unsupported media rejected");

		const auto tooBig = ValidateDownloadMedia({
			.exists = true,
			.mediaMatchesKind = true,
			.expectedSize = AgentFileStaging::kMaxFileBytes + 1,
		});
		check(!tooBig.has_value() && tooBig.error().code == u"file_too_large"_q,
			"Attachment > 50 MiB rejected before download");
	}

	// Test 2: Allowed document & photo download with SHA-256 verification and progress
	{
		const QByteArray fixture("attachment-payload-verified-123456");
		const auto expectedSha = QString::fromLatin1(
			QCryptographicHash::hash(fixture, QCryptographicHash::Sha256).toHex());

		const auto opId = operations.create({
			.principal = p1,
			.kind = OperationKind::FileDownload,
			.peerId = 111,
			.requiredPermission = ChatPermission::AttachmentsRead,
		});
		check(opId.has_value(), "Created download op");
		const auto part = staging.allocatePartFile(u"p1"_q);
		check(part.has_value(), "Allocated .part path");

		if (opId && part) {
			operations.markRunning(*opId, DispatchPhase::Dispatched);
			operations.updateProgress(*opId, 16, fixture.size());
			check(WriteBytes(*part, fixture), "Simulated loader wrote full bytes");

			const auto ok = FinalizeDownloadPart(
				operations,
				staging,
				*opId,
				p1,
				111,
				*part,
				u"doc.bin"_q,
				u"application/octet-stream"_q,
				fixture.size());
			check(ok, "FinalizeDownloadPart succeeded");
			check(!QFile::exists(*part), ".part file moved atomically on publish");

			const auto snap = operations.snapshot(p1, *opId, policy, acc);
			check(snap.has_value() && snap->state == OperationState::Succeeded,
				"Operation transitioned to succeeded");
			if (snap) {
				const auto artObj = snap->result.value(u"artifact"_q).toObject();
				check(artObj.value(u"sha256"_q).toString() == expectedSha,
					"Result artifact SHA-256 matches fixture");
				check(artObj.value(u"size"_q).toInteger() == fixture.size(),
					"Result artifact size matches fixture");
				check(QFile::exists(artObj.value(u"absolute_path"_q).toString()),
					"Published artifact exists on disk");
			}
		}
	}

	// Test 3: Incomplete download / size mismatch must NOT create artifact
	{
		const auto opId = operations.create({
			.principal = p1,
			.kind = OperationKind::FileDownload,
			.peerId = 111,
			.requiredPermission = ChatPermission::AttachmentsRead,
		});
		const auto part = staging.allocatePartFile(u"p1"_q);
		check(opId.has_value() && part.has_value(), "Allocated incomplete download op");
		if (opId && part) {
			check(WriteBytes(*part, QByteArray("partial")), "Wrote partial bytes");
			const auto ok = FinalizeDownloadPart(
				operations,
				staging,
				*opId,
				p1,
				111,
				*part,
				u"doc.bin"_q,
				u"application/octet-stream"_q,
				100);
			check(!ok, "Incomplete download rejected");
			check(!QFile::exists(*part), "Partial .part file cleaned up");

			const auto snap = operations.snapshot(p1, *opId, policy, acc);
			check(snap.has_value() && snap->state == OperationState::Failed,
				"Incomplete download marks operation failed");
		}
	}

	// Test 4: Concurrent transfer limit (2 per profile)
	{
		check(staging.tryAcquireTransferSlot(u"p1"_q), "Slot 1 acquired");
		check(staging.tryAcquireTransferSlot(u"p1"_q), "Slot 2 acquired");
		check(!staging.tryAcquireTransferSlot(u"p1"_q),
			"3rd concurrent transfer for same profile rejected");
		check(staging.tryAcquireTransferSlot(u"p2"_q),
			"Other profile still has independent transfer slots");
		staging.releaseTransferSlot(u"p1"_q);
		staging.releaseTransferSlot(u"p1"_q);
		staging.releaseTransferSlot(u"p2"_q);
	}

	// Test 5: 24h TTL expiration and startup cleanup preserve unrelated user files
	{
		const auto leftoverPart = staging.allocatePartFile(u"p1"_q);
		check(leftoverPart.has_value() && WriteBytes(*leftoverPart, QByteArray("stale")),
			"Created leftover .part");
		nowMs += AgentFileStaging::kArtifactTtlMs + 1;
		staging.cleanupOnStartup();
		check(!QFile::exists(*leftoverPart), "Startup cleanup removes leftover .part");
		check(QFile::exists(sourceFile), "Startup cleanup preserves user source file");
	}

	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}

	std::cout << "\nAll download tests passed!" << std::endl;
	return 0;
}
