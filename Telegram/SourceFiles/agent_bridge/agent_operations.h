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
#include <optional>
#include <vector>

namespace AgentBridge {

enum class OperationKind {
	HistoryRead,
	MessagesSearch,
	FileDownload,
	FileSend,
};

[[nodiscard]] QString OperationKindToString(OperationKind kind);
[[nodiscard]] bool IsWriteOperation(OperationKind kind);

enum class OperationState {
	Queued,
	Running,
	Succeeded,
	Failed,
	Cancelled,
	Unknown,
};

[[nodiscard]] QString OperationStateToString(OperationState state);
[[nodiscard]] bool IsTerminalOperationState(OperationState state);

enum class DispatchPhase {
	BeforeDispatch,
	Dispatched,
};

struct OperationError {
	QString code;
	QString message;
	int retryAfterSeconds = 0;
};

struct OperationProgress {
	qint64 processed = 0;
	qint64 total = 0;
};

struct OperationCreateParams {
	Principal principal;
	OperationKind kind = OperationKind::HistoryRead;
	uint64 peerId = 0;
	std::optional<ChatPermission> requiredPermission;
	int timeoutMs = 0;
	Fn<void()> onCancel;
};

struct OperationRecord {
	QString id;
	Principal principal;
	OperationKind kind = OperationKind::HistoryRead;
	OperationState state = OperationState::Queued;
	DispatchPhase dispatchPhase = DispatchPhase::BeforeDispatch;
	uint64 peerId = 0;
	std::optional<ChatPermission> requiredPermission;
	qint64 createdAtMs = 0;
	qint64 updatedAtMs = 0;
	qint64 completedAtMs = 0;
	int timeoutMs = 30000;
	qint64 serverMessageId = 0;
	QJsonObject result;
	std::optional<OperationError> error;
	std::optional<OperationProgress> progress;
	bool resultExpired = false;

	[[nodiscard]] QJsonObject toJson() const;
};

enum class OperationLookupError {
	NotFound,
	AccountInactive,
	ProfileDisabled,
	PermissionDenied,
};

class OperationManager final {
public:
	static constexpr int kMaxActivePerProfile = 8;
	static constexpr int kMaxActiveTotal = 32;
	static constexpr int kMaxResultJsonBytes = 4 * 1024 * 1024;
	static constexpr int kReadTimeoutMs = 30 * 1000;
	static constexpr int kFileTimeoutMs = 300 * 1000;
	static constexpr qint64 kReadPayloadTtlMs = 10 * 60 * 1000;
	static constexpr qint64 kWriteRecordTtlMs = 24LL * 60 * 60 * 1000;

	using Clock = Fn<qint64()>;

	explicit OperationManager(Clock clock = {});

	[[nodiscard]] base::expected<QString, OperationError> create(
		OperationCreateParams params);

	bool markRunning(
		const QString &operationId,
		DispatchPhase phase = DispatchPhase::BeforeDispatch);
	bool markDispatched(const QString &operationId);
	bool updateProgress(
		const QString &operationId,
		qint64 processed,
		qint64 total);
	bool complete(const QString &operationId, QJsonObject result);
	bool fail(
		const QString &operationId,
		const QString &code,
		const QString &message,
		int retryAfterSeconds = 0);

	[[nodiscard]] base::expected<OperationRecord, OperationLookupError> snapshot(
		const Principal &principal,
		const QString &operationId,
		const Policy &policy,
		const QString &activeAccountId);

	[[nodiscard]] base::expected<OperationRecord, OperationLookupError> cancel(
		const Principal &principal,
		const QString &operationId,
		const Policy &policy,
		const QString &activeAccountId);

	void checkTimeouts();
	void pruneExpired();
	void onAccountDeactivated(const QString &accountId);
	void onProfileRevoked(const QString &profileId);

	[[nodiscard]] int activeCountForProfile(const QString &profileId) const;
	[[nodiscard]] int totalActiveCount() const;
	[[nodiscard]] bool isActive(const QString &operationId) const;
	[[nodiscard]] int shortestTimeoutRemainingMs() const;

private:
	struct Entry {
		OperationRecord record;
		Fn<void()> onCancel;
	};

	[[nodiscard]] qint64 nowMs() const;
	[[nodiscard]] base::expected<Entry*, OperationLookupError> resolveAuthorizedEntry(
		const Principal &principal,
		const QString &operationId,
		const Policy &policy,
		const QString &activeAccountId);
	static QString GenerateOperationId();

	Clock _clock;
	QHash<QString, Entry> _entries;
};

} // namespace AgentBridge
