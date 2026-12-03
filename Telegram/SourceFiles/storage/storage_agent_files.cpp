/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#include "storage/storage_agent_files.h"

#include "agent_bridge/agent_settings.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRandomGenerator>
#include <QtCore/QRegularExpression>
#include <algorithm>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif // NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Storage {
namespace {

constexpr auto kCopyChunkBytes = 64 * 1024;

QString GenerateHexToken(int words = 4) {
	QString out;
	auto *rng = QRandomGenerator::system();
	for (auto i = 0; i < words; ++i) {
		out += QString::number(rng->generate(), 16).rightJustified(8, '0');
	}
	return out;
}

bool HasDotDotSegment(const QString &rawPath) {
	const auto normalized = QString(rawPath).replace(QLatin1Char('\\'), QLatin1Char('/'));
	const auto parts = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
	return parts.contains(u".."_q);
}

QString CleanCanonicalDir(const QString &dirPath) {
	const QFileInfo info(dirPath);
	if (!info.exists() || !info.isDir()) {
		return QString();
	}
	auto canon = info.canonicalFilePath();
	while (canon.endsWith(QLatin1Char('/')) && canon.size() > 3) {
		canon.chop(1);
	}
	return canon;
}

#ifdef Q_OS_WIN

struct WinHandleGuard {
	HANDLE handle = INVALID_HANDLE_VALUE;
	~WinHandleGuard() {
		if (handle != INVALID_HANDLE_VALUE) {
			CloseHandle(handle);
		}
	}
};

QString StripWinLongPrefix(QString path) {
	if (path.startsWith(u"\\\\?\\UNC\\"_q, Qt::CaseInsensitive)) {
		return u"\\\\"_q + path.mid(8);
	}
	if (path.startsWith(u"\\\\?\\"_q, Qt::CaseInsensitive)) {
		return path.mid(4);
	}
	return path;
}

bool HasReparsePointAlongPath(const QString &nativePath) {
	QString current;
	const auto parts = QDir::fromNativeSeparators(nativePath).split(
		QLatin1Char('/'),
		Qt::SkipEmptyParts);
	if (parts.isEmpty()) {
		return true;
	}
	for (auto i = 0; i < parts.size(); ++i) {
		if (i == 0) {
			current = parts[0];
			if (current.endsWith(QLatin1Char(':'))) {
				current += QLatin1Char('/');
				continue;
			}
		} else {
			if (!current.endsWith(QLatin1Char('/'))) {
				current += QLatin1Char('/');
			}
			current += parts[i];
		}
		const auto wPath = QDir::toNativeSeparators(current);
		const auto attrs = GetFileAttributesW(
			reinterpret_cast<const wchar_t*>(wPath.utf16()));
		if (attrs == INVALID_FILE_ATTRIBUTES) {
			return true;
		}
		if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
			return true;
		}
	}
	return false;
}

bool IsPathStrictlyInsideRoot(const QString &finalFile, const QString &canonRoot) {
	auto cleanFile = QDir::fromNativeSeparators(StripWinLongPrefix(finalFile));
	auto cleanRoot = QDir::fromNativeSeparators(canonRoot);
	if (!cleanRoot.endsWith(QLatin1Char('/'))) {
		cleanRoot += QLatin1Char('/');
	}
	return cleanFile.startsWith(cleanRoot, Qt::CaseInsensitive);
}

#else

bool IsPathStrictlyInsideRoot(const QString &finalFile, const QString &canonRoot) {
	auto cleanRoot = canonRoot;
	if (!cleanRoot.endsWith(QLatin1Char('/'))) {
		cleanRoot += QLatin1Char('/');
	}
	return finalFile.startsWith(cleanRoot, Qt::CaseSensitive);
}

#endif

base::expected<QString, AgentFileError> ComputeFileSha256(const QString &path) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Cannot open staged file for verification"_q,
		});
	}
	QCryptographicHash hash(QCryptographicHash::Sha256);
	QByteArray buf(kCopyChunkBytes, Qt::Uninitialized);
	while (!f.atEnd()) {
		const auto n = f.read(buf.data(), buf.size());
		if (n < 0) {
			return base::make_unexpected(AgentFileError{
				.code = u"io_error"_q,
				.message = u"Failed reading staged file"_q,
			});
		}
		if (n > 0) {
			hash.addData(QByteArrayView(buf.constData(), n));
		}
	}
	return QString::fromLatin1(hash.result().toHex());
}

} // namespace

QJsonObject ArtifactRecord::toJson() const {
	QJsonObject obj;
	obj[u"artifact_id"_q] = artifactId;
	obj[u"size"_q] = size;
	obj[u"file_name"_q] = fileName;
	obj[u"mime_type"_q] = mimeType;
	obj[u"sha256"_q] = sha256;
	obj[u"absolute_path"_q] = absolutePath;
	return obj;
}

AgentFileStaging::AgentFileStaging(QString baseDir, Clock clock)
: _baseDir(std::move(baseDir))
, _clock(std::move(clock)) {
	if (!_clock) {
		_clock = [] { return QDateTime::currentMSecsSinceEpoch(); };
	}
}

void AgentFileStaging::setBaseDir(QString baseDir) {
	_baseDir = std::move(baseDir);
}

qint64 AgentFileStaging::nowMs() const {
	return _clock ? _clock() : QDateTime::currentMSecsSinceEpoch();
}

QString AgentFileStaging::SanitizeId(const QString &id) {
	QString clean;
	clean.reserve(id.size());
	for (const auto ch : id) {
		if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('-')) {
			clean.append(ch);
		}
	}
	return clean.isEmpty() ? u"default"_q : clean;
}

QString AgentFileStaging::SanitizeFileName(const QString &name) {
	auto base = QFileInfo(name.trimmed()).fileName();
	base.replace(QRegularExpression(u"[\\\\/:*?\"<>|\\x00-\\x1f]"_q), u"_"_q);
	if (base.isEmpty() || base == u"."_q || base == u".."_q) {
		return u"file.bin"_q;
	}
	return base;
}

QString AgentFileStaging::profileDir(const QString &profileId) const {
	return _baseDir + u"/profiles/"_q + SanitizeId(profileId);
}

QString AgentFileStaging::profileTmpDir(const QString &profileId) const {
	return profileDir(profileId) + u"/tmp"_q;
}

QString AgentFileStaging::profileArtifactsDir(const QString &profileId) const {
	return profileDir(profileId) + u"/artifacts"_q;
}

QString AgentFileStaging::profileSendDir(const QString &profileId) const {
	return profileDir(profileId) + u"/send"_q;
}

qint64 AgentFileStaging::SumDirectoryBytes(const QString &dirPath) {
	qint64 total = 0;
	QDirIterator it(dirPath, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		it.next();
		total += it.fileInfo().size();
	}
	return total;
}

qint64 AgentFileStaging::profileStagingBytes(const QString &profileId) const {
	if (_baseDir.isEmpty()) {
		return 0;
	}
	return SumDirectoryBytes(profileDir(profileId));
}

int AgentFileStaging::activeTransfers(const QString &profileId) const {
	return _activeTransfers.value(profileId, 0);
}

bool AgentFileStaging::tryAcquireTransferSlot(const QString &profileId) {
	const auto cur = _activeTransfers.value(profileId, 0);
	if (cur >= kMaxConcurrentTransfersPerProfile) {
		return false;
	}
	_activeTransfers[profileId] = cur + 1;
	return true;
}

void AgentFileStaging::releaseTransferSlot(const QString &profileId) {
	const auto it = _activeTransfers.find(profileId);
	if (it == _activeTransfers.end()) {
		return;
	}
	if (it.value() <= 1) {
		_activeTransfers.erase(it);
	} else {
		it.value() -= 1;
	}
}

void AgentFileStaging::cleanupOnStartup() {
	if (_baseDir.isEmpty()) {
		return;
	}
	const QString profilesRoot = _baseDir + u"/profiles"_q;
	QDir rootDir(profilesRoot);
	if (!rootDir.exists()) {
		return;
	}

	const auto now = nowMs();
	const auto profileEntries = rootDir.entryInfoList(
		QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
	for (const auto &pEntry : profileEntries) {
		// Remove all leftover .part files and send staging files on startup
		QDir(pEntry.absoluteFilePath() + u"/tmp"_q).removeRecursively();
		QDir(pEntry.absoluteFilePath() + u"/send"_q).removeRecursively();

		// Remove expired artifact directories older than 24h
		const QDir artDir(pEntry.absoluteFilePath() + u"/artifacts"_q);
		if (artDir.exists()) {
			const auto artEntries = artDir.entryInfoList(
				QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
			for (const auto &aEntry : artEntries) {
				const auto mtime = aEntry.lastModified().toMSecsSinceEpoch();
				if (mtime > 0 && (now - mtime) >= kArtifactTtlMs) {
					QDir(aEntry.absoluteFilePath()).removeRecursively();
				}
			}
		}
	}
	pruneExpired();
}

void AgentFileStaging::pruneExpired() {
	const auto now = nowMs();
	for (auto it = _artifacts.begin(); it != _artifacts.end();) {
		if ((now - it->createdAtMs) >= kArtifactTtlMs
			|| !QFileInfo::exists(it->absolutePath)) {
			QDir(QFileInfo(it->absolutePath).absolutePath()).removeRecursively();
			it = _artifacts.erase(it);
		} else {
			++it;
		}
	}
}

base::expected<QString, AgentFileError> AgentFileStaging::allocatePartFile(
		const QString &profileId,
		const QString &extension) {
	if (_baseDir.isEmpty()) {
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Staging directory is not configured"_q,
		});
	}
	const auto tmpDir = profileTmpDir(profileId);
	if (!QDir().mkpath(tmpDir)) {
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed to create staging temp directory"_q,
		});
	}
	auto suffix = u".part"_q;
	if (!extension.isEmpty()) {
		const auto cleanExt = SanitizeFileName(extension);
		suffix = u"."_q + cleanExt + u".part"_q;
	}
	return tmpDir + u"/"_q + GenerateHexToken(4) + suffix;
}

void AgentFileStaging::removePartFile(const QString &partPath) {
	if (!partPath.isEmpty()) {
		QFile::remove(partPath);
	}
}

void AgentFileStaging::removeStagedFile(const QString &stagedPath) {
	if (!stagedPath.isEmpty() && !_baseDir.isEmpty()) {
		const auto cleanBase = CleanCanonicalDir(_baseDir);
		const auto cleanStaged = QFileInfo(stagedPath).canonicalFilePath();
		if (!cleanBase.isEmpty()
			&& !cleanStaged.isEmpty()
			&& IsPathStrictlyInsideRoot(cleanStaged, cleanBase)) {
			QFile::remove(cleanStaged);
		}
	}
}

base::expected<ArtifactRecord, AgentFileError> AgentFileStaging::publishDownloadedPart(
		const QString &profileId,
		const QString &accountId,
		uint64 peerId,
		const QString &partPath,
		const QString &fileName,
		const QString &mimeType,
		qint64 expectedSize) {
	pruneExpired();

	const QFileInfo partInfo(partPath);
	if (!partInfo.exists() || !partInfo.isFile() || partInfo.isSymLink()) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"download_incomplete"_q,
			.message = u"Downloaded partial file is missing or invalid"_q,
		});
	}

	const auto actualSize = partInfo.size();
	if (actualSize <= 0) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"download_incomplete"_q,
			.message = u"Downloaded file is empty"_q,
		});
	}
	if (actualSize > kMaxFileBytes) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"file_too_large"_q,
			.message = u"Downloaded file exceeds 50 MiB limit"_q,
		});
	}
	if (expectedSize > 0 && actualSize != expectedSize) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"download_incomplete"_q,
			.message = u"Downloaded file size does not match expected size"_q,
		});
	}

	// partPath is already inside profileDir; existing quota covers artifacts + send + tmp
	if (profileStagingBytes(profileId) > kMaxProfileStagingBytes) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"staging_full"_q,
			.message = u"Profile staging quota (500 MiB) exceeded"_q,
		});
	}

	const auto shaRes = ComputeFileSha256(partPath);
	if (!shaRes) {
		removePartFile(partPath);
		return base::make_unexpected(shaRes.error());
	}

	const auto artifactId = u"art_"_q + GenerateHexToken(3);
	const auto safeName = SanitizeFileName(fileName);
	const auto destDir = profileArtifactsDir(profileId) + u"/"_q + artifactId;
	if (!QDir().mkpath(destDir)) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed to create artifact directory"_q,
		});
	}

	const auto destPath = destDir + u"/"_q + safeName;
	if (!QFile::rename(partPath, destPath)) {
		removePartFile(partPath);
		QDir(destDir).removeRecursively();
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed to atomically publish artifact"_q,
		});
	}

	ArtifactRecord rec{
		.artifactId = artifactId,
		.profileId = profileId,
		.accountId = accountId,
		.peerId = peerId,
		.size = actualSize,
		.fileName = safeName,
		.mimeType = mimeType,
		.sha256 = *shaRes,
		.absolutePath = QFileInfo(destPath).absoluteFilePath(),
		.createdAtMs = nowMs(),
	};
	_artifacts.insert(artifactId, rec);
	return rec;
}

base::expected<StagedUploadFile, AgentFileError> AgentFileStaging::stageUploadSource(
		const QString &profileId,
		const QString &sourcePath,
		const QStringList &allowedRoots) {
	pruneExpired();

	const auto trimmed = sourcePath.trimmed();
	if (trimmed.isEmpty() || _baseDir.isEmpty()) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Source path is empty or staging is unconfigured"_q,
		});
	}
	if (HasDotDotSegment(trimmed)) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Path traversal is not allowed"_q,
		});
	}
	const QFileInfo rawInfo(trimmed);
	if (!rawInfo.isAbsolute()) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Source path must be absolute"_q,
		});
	}

	QString matchedRootCanon;
	for (const auto &root : allowedRoots) {
		if (!Agent::Settings::IsValidUploadRoot(root)) {
			continue;
		}
#ifdef Q_OS_WIN
		if (HasReparsePointAlongPath(QDir::toNativeSeparators(root))) {
			continue;
		}
#endif
		const auto canonRoot = CleanCanonicalDir(root);
		if (canonRoot.isEmpty()) {
			continue;
		}
		if (IsPathStrictlyInsideRoot(rawInfo.absoluteFilePath(), canonRoot)) {
			matchedRootCanon = canonRoot;
			break;
		}
	}

	if (matchedRootCanon.isEmpty()) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Source file is outside allowed upload roots"_q,
		});
	}

#ifdef Q_OS_WIN
	const auto nativeSource = QDir::toNativeSeparators(rawInfo.absoluteFilePath());
	if (HasReparsePointAlongPath(nativeSource)) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Symlinks, junctions, and reparse points are not allowed"_q,
		});
	}

	WinHandleGuard guard;
	guard.handle = CreateFileW(
		reinterpret_cast<const wchar_t*>(nativeSource.utf16()),
		GENERIC_READ,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
		nullptr,
		OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
		nullptr);
	if (guard.handle == INVALID_HANDLE_VALUE) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Cannot open source file"_q,
		});
	}

	if (GetFileType(guard.handle) != FILE_TYPE_DISK) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Special files and devices are not allowed"_q,
		});
	}

	BY_HANDLE_FILE_INFORMATION fileInfo{};
	if (!GetFileInformationByHandle(guard.handle, &fileInfo)
		|| (fileInfo.dwFileAttributes
			& (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Source must be a regular file"_q,
		});
	}

	wchar_t finalBuf[4096];
	const auto finalLen = GetFinalPathNameByHandleW(
		guard.handle,
		finalBuf,
		sizeof(finalBuf) / sizeof(wchar_t),
		FILE_NAME_NORMALIZED);
	if (finalLen == 0 || finalLen >= (sizeof(finalBuf) / sizeof(wchar_t))) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Cannot verify opened file path"_q,
		});
	}
	const auto finalPath = QString::fromWCharArray(finalBuf, int(finalLen));
	if (!IsPathStrictlyInsideRoot(finalPath, matchedRootCanon)) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Resolved source path escapes allowed upload root"_q,
		});
	}

	LARGE_INTEGER liSize{};
	if (!GetFileSizeEx(guard.handle, &liSize)) {
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed to query source file size"_q,
		});
	}
	const qint64 fileSize = liSize.QuadPart;
#else
	const auto encodedPath = QFile::encodeName(rawInfo.absoluteFilePath());
	const int fd = ::open(encodedPath.constData(), O_RDONLY | O_NOFOLLOW);
	if (fd < 0) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Cannot open source file without following symlinks"_q,
		});
	}
	struct FdGuard {
		int fd;
		~FdGuard() { if (fd >= 0) ::close(fd); }
	} fdGuard{ fd };

	struct stat st{};
	if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Source must be a regular file"_q,
		});
	}
	const auto canonFile = rawInfo.canonicalFilePath();
	if (canonFile.isEmpty() || !IsPathStrictlyInsideRoot(canonFile, matchedRootCanon)) {
		return base::make_unexpected(AgentFileError{
			.code = u"source_outside_roots"_q,
			.message = u"Resolved source path escapes allowed upload root"_q,
		});
	}
	const qint64 fileSize = st.st_size;
#endif

	if (fileSize <= 0) {
		return base::make_unexpected(AgentFileError{
			.code = u"invalid_request"_q,
			.message = u"Source file must not be empty"_q,
		});
	}
	if (fileSize > kMaxFileBytes) {
		return base::make_unexpected(AgentFileError{
			.code = u"file_too_large"_q,
			.message = u"Source file exceeds 50 MiB limit"_q,
		});
	}
	if (profileStagingBytes(profileId) + fileSize > kMaxProfileStagingBytes) {
		return base::make_unexpected(AgentFileError{
			.code = u"staging_full"_q,
			.message = u"Profile staging quota (500 MiB) exceeded"_q,
		});
	}

	const auto partRes = allocatePartFile(profileId);
	if (!partRes) {
		return base::make_unexpected(partRes.error());
	}
	const auto partPath = *partRes;

	QFile outPart(partPath);
	if (!outPart.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed to open staging .part file"_q,
		});
	}

	QCryptographicHash hasher(QCryptographicHash::Sha256);
	QByteArray buf(kCopyChunkBytes, Qt::Uninitialized);
	qint64 copied = 0;

#ifdef Q_OS_WIN
	DWORD bytesRead = 0;
	while (ReadFile(guard.handle, buf.data(), DWORD(buf.size()), &bytesRead, nullptr)) {
		if (bytesRead == 0) {
			break;
		}
		if (copied + qint64(bytesRead) > kMaxFileBytes) {
			outPart.close();
			removePartFile(partPath);
			return base::make_unexpected(AgentFileError{
				.code = u"file_too_large"_q,
				.message = u"Source file grew past 50 MiB during staging"_q,
			});
		}
		if (outPart.write(buf.constData(), qint64(bytesRead)) != qint64(bytesRead)) {
			outPart.close();
			removePartFile(partPath);
			return base::make_unexpected(AgentFileError{
				.code = u"io_error"_q,
				.message = u"Failed writing staging copy"_q,
			});
		}
		hasher.addData(QByteArrayView(buf.constData(), qint64(bytesRead)));
		copied += qint64(bytesRead);
	}
#else
	ssize_t bytesRead = 0;
	while ((bytesRead = ::read(fd, buf.data(), size_t(buf.size()))) > 0) {
		if (copied + qint64(bytesRead) > kMaxFileBytes) {
			outPart.close();
			removePartFile(partPath);
			return base::make_unexpected(AgentFileError{
				.code = u"file_too_large"_q,
				.message = u"Source file grew past 50 MiB during staging"_q,
			});
		}
		if (outPart.write(buf.constData(), qint64(bytesRead)) != qint64(bytesRead)) {
			outPart.close();
			removePartFile(partPath);
			return base::make_unexpected(AgentFileError{
				.code = u"io_error"_q,
				.message = u"Failed writing staging copy"_q,
			});
		}
		hasher.addData(QByteArrayView(buf.constData(), qint64(bytesRead)));
		copied += qint64(bytesRead);
	}
	if (bytesRead < 0) {
		outPart.close();
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed reading source file"_q,
		});
	}
#endif

	if (!outPart.flush()) {
		outPart.close();
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed flushing staging copy"_q,
		});
	}
	outPart.close();

	const auto sendDir = profileSendDir(profileId);
	if (!QDir().mkpath(sendDir)) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed to create send staging directory"_q,
		});
	}

	const auto safeName = SanitizeFileName(rawInfo.fileName());
	const auto stagedPath = sendDir + u"/"_q + GenerateHexToken(3) + u"_"_q + safeName;
	if (!QFile::rename(partPath, stagedPath)) {
		removePartFile(partPath);
		return base::make_unexpected(AgentFileError{
			.code = u"io_error"_q,
			.message = u"Failed to finalize send staging copy"_q,
		});
	}

	return StagedUploadFile{
		.stagedPath = QFileInfo(stagedPath).absoluteFilePath(),
		.sha256 = QString::fromLatin1(hasher.result().toHex()),
		.size = copied,
		.fileName = safeName,
	};
}

base::expected<ArtifactRecord, AgentFileError> AgentFileStaging::resolveArtifact(
		const AgentBridge::Principal &principal,
		const QString &artifactId,
		const AgentBridge::Policy &policy,
		const QString &activeAccountId) {
	pruneExpired();

	if (!principal.valid()
		|| activeAccountId.isEmpty()
		|| principal.accountId != activeAccountId) {
		return base::make_unexpected(AgentFileError{
			.code = u"account_inactive"_q,
			.message = u"Bound account is not active"_q,
		});
	}

	const auto *profile = policy.profileById(principal.profileId);
	if (!profile || !profile->enabled) {
		return base::make_unexpected(AgentFileError{
			.code = u"profile_disabled"_q,
			.message = u"Profile is disabled"_q,
		});
	}

	const auto it = _artifacts.constFind(artifactId);
	if (it == _artifacts.cend()
		|| it->profileId != principal.profileId
		|| it->accountId != principal.accountId) {
		return base::make_unexpected(AgentFileError{
			.code = u"not_found"_q,
			.message = u"Artifact not found"_q,
		});
	}

	if (!policy.hasChatAccess(principal, it->peerId)) {
		return base::make_unexpected(AgentFileError{
			.code = u"not_found"_q,
			.message = u"Artifact not found"_q,
		});
	}
	if (!policy.authorize(
			principal,
			it->peerId,
			AgentBridge::ChatPermission::AttachmentsRead)) {
		return base::make_unexpected(AgentFileError{
			.code = u"permission_denied"_q,
			.message = u"Attachment access revoked"_q,
		});
	}

	if (!QFileInfo::exists(it->absolutePath)) {
		return base::make_unexpected(AgentFileError{
			.code = u"not_found"_q,
			.message = u"Artifact file missing on disk"_q,
		});
	}

	return *it;
}

void AgentFileStaging::revokeProfile(const QString &profileId) {
	if (profileId.isEmpty()) {
		return;
	}
	for (auto it = _artifacts.begin(); it != _artifacts.end();) {
		if (it->profileId == profileId) {
			it = _artifacts.erase(it);
		} else {
			++it;
		}
	}
	if (!_baseDir.isEmpty()) {
		QDir(profileDir(profileId)).removeRecursively();
	}
}

} // namespace Storage
