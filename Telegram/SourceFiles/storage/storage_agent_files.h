/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#pragma once

#include "agent_bridge/agent_policy.h"
#include "base/basic_types.h"
#include "base/expected.h"

#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace Storage {

struct StagedUploadFile {
	QString stagedPath;
	QString sha256;
	qint64 size = 0;
	QString fileName;
};

struct ArtifactRecord {
	QString artifactId;
	QString profileId;
	QString accountId;
	uint64 peerId = 0;
	qint64 size = 0;
	QString fileName;
	QString mimeType;
	QString sha256;
	QString absolutePath;
	qint64 createdAtMs = 0;

	[[nodiscard]] QJsonObject toJson() const;
};

struct AgentFileError {
	QString code;
	QString message;
};

class AgentFileStaging final {
public:
	static constexpr qint64 kMaxFileBytes = 50LL * 1024 * 1024;
	static constexpr qint64 kMaxProfileStagingBytes = 500LL * 1024 * 1024;
	static constexpr int kMaxConcurrentTransfersPerProfile = 2;
	static constexpr qint64 kArtifactTtlMs = 24LL * 60 * 60 * 1000;

	using Clock = Fn<qint64()>;

	explicit AgentFileStaging(QString baseDir = {}, Clock clock = {});

	void setBaseDir(QString baseDir);
	[[nodiscard]] const QString &baseDir() const {
		return _baseDir;
	}

	void cleanupOnStartup();
	void pruneExpired();

	[[nodiscard]] base::expected<QString, AgentFileError> allocatePartFile(
		const QString &profileId,
		const QString &extension = {});
	void removePartFile(const QString &partPath);

	[[nodiscard]] base::expected<ArtifactRecord, AgentFileError> publishDownloadedPart(
		const QString &profileId,
		const QString &accountId,
		uint64 peerId,
		const QString &partPath,
		const QString &fileName,
		const QString &mimeType,
		qint64 expectedSize = 0);

	[[nodiscard]] base::expected<StagedUploadFile, AgentFileError> stageUploadSource(
		const QString &profileId,
		const QString &sourcePath,
		const QStringList &allowedRoots);

	[[nodiscard]] base::expected<ArtifactRecord, AgentFileError> resolveArtifact(
		const AgentBridge::Principal &principal,
		const QString &artifactId,
		const AgentBridge::Policy &policy,
		const QString &activeAccountId);

	void removeStagedFile(const QString &stagedPath);
	void revokeProfile(const QString &profileId);

	[[nodiscard]] qint64 profileStagingBytes(const QString &profileId) const;
	[[nodiscard]] int activeTransfers(const QString &profileId) const;
	bool tryAcquireTransferSlot(const QString &profileId);
	void releaseTransferSlot(const QString &profileId);

private:
	[[nodiscard]] qint64 nowMs() const;
	[[nodiscard]] QString profileDir(const QString &profileId) const;
	[[nodiscard]] QString profileTmpDir(const QString &profileId) const;
	[[nodiscard]] QString profileArtifactsDir(const QString &profileId) const;
	[[nodiscard]] QString profileSendDir(const QString &profileId) const;
	[[nodiscard]] static QString SanitizeId(const QString &id);
	[[nodiscard]] static QString SanitizeFileName(const QString &name);
	[[nodiscard]] static qint64 SumDirectoryBytes(const QString &dirPath);

	QString _baseDir;
	Clock _clock;
	QHash<QString, ArtifactRecord> _artifacts;
	QHash<QString, int> _activeTransfers;
};

} // namespace Storage
