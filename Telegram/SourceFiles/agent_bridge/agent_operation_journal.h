/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#pragma once

#include "agent_bridge/agent_operations.h"
#include "agent_bridge/agent_policy.h"
#include "base/basic_types.h"
#include "base/expected.h"

#include <QtCore/QHash>
#include <QtCore/QString>
#include <optional>

namespace AgentBridge {

struct JournalEntry {
	QString clientRequestId;
	QString profileId;
	QString accountId;
	uint64 peerId = 0;
	QString requestHash;
	QString fileSha256;
	QString operationId;
	OperationState state = OperationState::Queued;
	DispatchPhase dispatchPhase = DispatchPhase::BeforeDispatch;
	qint64 serverMessageId = 0;
	QString errorCode;
	QString errorMessage;
	qint64 createdAtMs = 0;
	qint64 updatedAtMs = 0;
	qint64 completedAtMs = 0;

	[[nodiscard]] OperationRecord toOperationRecord(bool resultExpired = true) const;
};

struct JournalError {
	QString code;
	QString message;
	int httpStatus = 500;
};

[[nodiscard]] QString CanonicalSendRequestHash(
	const QString &chatId,
	const QString &kind,
	const QString &caption,
	qint64 replyTo,
	const QString &sourcePath);

class OperationJournal final {
public:
	static constexpr int kMaxEntries = 10000;
	static constexpr qint64 kTtlMs = 24LL * 60 * 60 * 1000;

	using Clock = Fn<qint64()>;

	explicit OperationJournal(QString filePath = {}, Clock clock = {});

	void setFilePath(QString filePath);
	void setMaxEntriesForTests(int maxEntries);
	bool load();
	[[nodiscard]] bool save() const;

	[[nodiscard]] base::expected<std::optional<JournalEntry>, JournalError> lookupOrCheckConflict(
		const Principal &principal,
		const QString &clientRequestId,
		const QString &requestHash);

	[[nodiscard]] base::expected<void, JournalError> reserve(JournalEntry entry);

	bool updateFileSha256AndMarkDispatched(
		const Principal &principal,
		const QString &clientRequestId,
		const QString &fileSha256);

	bool recordTerminal(
		const Principal &principal,
		const QString &clientRequestId,
		OperationState state,
		qint64 serverMessageId = 0,
		const QString &errorCode = {},
		const QString &errorMessage = {});

	[[nodiscard]] std::optional<JournalEntry> findByOperationId(
		const Principal &principal,
		const QString &operationId) const;

	void onProfileRevoked(const QString &profileId);
	void pruneExpired();
	[[nodiscard]] int size() const {
		return int(_entries.size());
	}

private:
	[[nodiscard]] qint64 nowMs() const;
	[[nodiscard]] static QString MakeKey(
		const QString &profileId,
		const QString &accountId,
		const QString &clientRequestId);

	QString _filePath;
	Clock _clock;
	int _maxEntries = kMaxEntries;
	QHash<QString, JournalEntry> _entries;
};

} // namespace AgentBridge
