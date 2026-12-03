/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_policy.h"
#include "storage/storage_agent_files.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
#include <iostream>

using namespace AgentBridge;
using namespace Storage;

namespace {

bool CreateWriteFile(const QString &path, const QByteArray &data) {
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
	check(temp.isValid(), "Temporary directory created");
	if (!temp.isValid()) {
		return 1;
	}

	const auto rootDir = temp.path() + u"/allowed_root"_q;
	const auto outsideDir = temp.path() + u"/outside"_q;
	const auto stagingDir = temp.path() + u"/staging"_q;
	QDir().mkpath(rootDir);
	QDir().mkpath(outsideDir);

	const auto safeFile = rootDir + u"/hello.txt"_q;
	const auto outsideFile = outsideDir + u"/secret.txt"_q;
	const QByteArray sampleData("hello-wickedgram-agent-file");
	const auto expectedHash = QString::fromLatin1(
		QCryptographicHash::hash(sampleData, QCryptographicHash::Sha256).toHex());

	check(CreateWriteFile(safeFile, sampleData), "Created allowed fixture file");
	check(CreateWriteFile(outsideFile, QByteArray("outside-secret")),
		"Created outside fixture file");

	qint64 nowMs = 1700000000000LL;
	AgentFileStaging staging(stagingDir, [&] { return nowMs; });
	const QStringList roots = { rootDir };

	// Test 1: Source inside allowed root stages safely without altering source
	{
		const auto staged = staging.stageUploadSource(u"p1"_q, safeFile, roots);
		check(staged.has_value(), "Valid file inside root stages cleanly");
		if (staged) {
			check(staged->size == sampleData.size(), "Staged size matches");
			check(staged->sha256 == expectedHash, "Staged SHA-256 matches");
			check(QFile::exists(staged->stagedPath), "Staged file exists on disk");
			check(QFile::exists(safeFile), "Original user source file preserved");
		}
	}

	// Test 2: Source outside roots rejected
	{
		const auto res = staging.stageUploadSource(u"p1"_q, outsideFile, roots);
		check(!res.has_value() && res.error().code == u"source_outside_roots"_q,
			"Source outside roots rejected");
	}

	// Test 3: Path traversal ('..') rejected
	{
		const auto traversal = rootDir + u"/../outside/secret.txt"_q;
		const auto res = staging.stageUploadSource(u"p1"_q, traversal, roots);
		check(!res.has_value() && res.error().code == u"source_outside_roots"_q,
			"Path traversal with '..' rejected");
	}

	// Test 4: Directory and special device path rejected
	{
		const auto dirRes = staging.stageUploadSource(u"p1"_q, rootDir, roots);
		check(!dirRes.has_value(), "Directory rejected as upload source");

#ifdef Q_OS_WIN
		const auto conRes = staging.stageUploadSource(
			u"p1"_q, rootDir + u"/CON"_q, roots);
		check(!conRes.has_value(), "Windows reserved device name CON rejected");
#endif
	}

	// Test 5: Junction / symlink escape rejected
	{
		const auto linkPath = rootDir + u"/escape_link"_q;
		bool linkCreated = false;
#ifdef Q_OS_WIN
		QProcess proc;
		proc.start(u"cmd.exe"_q, {
			u"/c"_q,
			u"mklink"_q,
			u"/J"_q,
			QDir::toNativeSeparators(linkPath),
			QDir::toNativeSeparators(outsideDir),
		});
		if (proc.waitForFinished(3000) && proc.exitCode() == 0) {
			linkCreated = true;
		}
#else
		linkCreated = QFile::link(outsideDir, linkPath);
#endif
		if (linkCreated) {
			const auto res = staging.stageUploadSource(
				u"p1"_q, linkPath + u"/secret.txt"_q, roots);
			check(!res.has_value() && res.error().code == u"source_outside_roots"_q,
				"Junction / symlink escape rejected");
		} else {
			std::cout << "INFO: Skipping symlink/junction test (OS refused link creation)" << std::endl;
		}
	}

	// Test 6: File > 50 MiB rejected without copying into staging
	{
		const auto bigPath = rootDir + u"/too_big.bin"_q;
		QFile big(bigPath);
		check(big.open(QIODevice::WriteOnly), "Open oversized fixture");
		check(big.resize(AgentFileStaging::kMaxFileBytes + 1),
			"Resize oversized fixture > 50 MiB");
		big.close();

		const auto beforeBytes = staging.profileStagingBytes(u"p1"_q);
		const auto res = staging.stageUploadSource(u"p1"_q, bigPath, roots);
		check(!res.has_value() && res.error().code == u"file_too_large"_q,
			"File > 50 MiB rejected with file_too_large");
		check(staging.profileStagingBytes(u"p1"_q) == beforeBytes,
			"Rejected oversized file did not consume staging quota");
		QFile::remove(bigPath);
	}

	// Test 7: Staging quota (500 MiB) enforced per profile
	{
		const auto chunkPath = rootDir + u"/chunk_50m.bin"_q;
		QFile chunk(chunkPath);
		check(chunk.open(QIODevice::WriteOnly), "Open 50 MiB chunk");
		check(chunk.resize(AgentFileStaging::kMaxFileBytes), "Resize 50 MiB chunk");
		chunk.close();

		// Stage 10 chunks for p_quota = 500 MiB
		auto okCount = 0;
		for (auto i = 0; i < 10; ++i) {
			const auto staged = staging.stageUploadSource(u"p_quota"_q, chunkPath, roots);
			if (staged) {
				++okCount;
			}
		}
		check(okCount == 10, "Staged 10 x 50 MiB = 500 MiB up to profile limit");

		const auto eleventh = staging.stageUploadSource(u"p_quota"_q, safeFile, roots);
		check(!eleventh.has_value() && eleventh.error().code == u"staging_full"_q,
			"Staging beyond 500 MiB rejected with staging_full");
		QFile::remove(chunkPath);
		staging.revokeProfile(u"p_quota"_q);
	}

	// Test 8: Artifact ownership and ACL re-check
	{
		const auto acc = u"10001"_q;
		Policy policy;
		Profile p1;
		p1.id = u"p1"_q;
		p1.accountId = acc;
		p1.tokenHash = HashToken(u"t1"_q);
		p1.enabled = true;
		p1.allowedChats.push_back({ 111, { ChatPermission::HistoryRead, ChatPermission::AttachmentsRead } });
		policy.addProfile(p1);

		Profile p2;
		p2.id = u"p2"_q;
		p2.accountId = acc;
		p2.tokenHash = HashToken(u"t2"_q);
		p2.enabled = true;
		p2.allowedChats.push_back({ 111, { ChatPermission::HistoryRead, ChatPermission::AttachmentsRead } });
		policy.addProfile(p2);

		const auto part = staging.allocatePartFile(u"p1"_q);
		check(part.has_value(), "Allocated .part file");
		if (part) {
			check(CreateWriteFile(*part, sampleData), "Wrote .part data");
			const auto art = staging.publishDownloadedPart(
				u"p1"_q, acc, 111, *part, u"hello.txt"_q, u"text/plain"_q, sampleData.size());
			check(art.has_value() && art->sha256 == expectedHash,
				"Published artifact with matching SHA-256");
			if (art) {
				const auto ownerRes = staging.resolveArtifact(
					{ u"p1"_q, acc }, art->artifactId, policy, acc);
				check(ownerRes.has_value(), "Owner resolves artifact");

				const auto wrongOwner = staging.resolveArtifact(
					{ u"p2"_q, acc }, art->artifactId, policy, acc);
				check(!wrongOwner.has_value(), "Wrong owner cannot resolve artifact");

				// Revoke ACL -> owner loses access
				auto revoked = p1;
				revoked.allowedChats.clear();
				policy.updateProfile(u"p1"_q, revoked);
				const auto afterRevoke = staging.resolveArtifact(
					{ u"p1"_q, acc }, art->artifactId, policy, acc);
				check(!afterRevoke.has_value(),
					"ACL revoke blocks artifact path resolution");
			}
		}
	}

	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}

	std::cout << "\nAll file policy tests passed!" << std::endl;
	return 0;
}
