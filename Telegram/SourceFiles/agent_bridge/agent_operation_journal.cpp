/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#include "agent_bridge/agent_operation_journal.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QSaveFile>

namespace AgentBridge {
namespace {

QString DispatchPhaseToString(DispatchPhase phase) {
	return (phase == DispatchPhase::Dispatched)
		? u"dispatched"_q
		: u"before_dispatch"_q;
}

DispatchPhase DispatchPhaseFromString(const QString &str) {
	return (str == u"dispatched"_q)
		? DispatchPhase::Dispatched
		: DispatchPhase::BeforeDispatch;
}

OperationState OperationStateFromString(const QString &str) {
	if (str == u"queued"_q) return OperationState::Queued;
	if (str == u"running"_q) return OperationState::Running;
	if (str == u"succeeded"_q) return OperationState::Succeeded;
	if (str == u"failed"_q) return OperationState::Failed;
	if (str == u"cancelled"_q) return OperationState::Cancelled;
	return OperationState::Unknown;
}

} // namespace

OperationRecord JournalEntry::toOperationRecord(bool expiredFlag) const {
	OperationRecord rec;
	rec.id = operationId;
	rec.principal = Principal{ profileId, accountId };
	rec.kind = OperationKind::FileSend;
	rec.state = state;
	rec.dispatchPhase = dispatchPhase;
	rec.peerId = peerId;
	rec.requiredPermission = ChatPermission::FilesSend;
	rec.createdAtMs = createdAtMs;
	rec.updatedAtMs = updatedAtMs;
	rec.completedAtMs = completedAtMs;
	rec.serverMessageId = serverMessageId;
	rec.resultExpired = expiredFlag;
	if (!errorCode.isEmpty() || !errorMessage.isEmpty()) {
		rec.error = OperationError{
			.code = errorCode,
			.message = errorMessage,
		};
	}
	return rec;
}

QString CanonicalSendRequestHash(
		const QString &chatId,
		const QString &kind,
		const QString &caption,
		qint64 replyTo,
		const QString &sourcePath) {
	QJsonObject obj;
	obj[u"caption"_q] = caption;
	obj[u"chat_id"_q] = chatId;
	obj[u"kind"_q] = kind;
	obj[u"reply_to"_q] = replyTo;
	obj[u"source_path"_q] = sourcePath;
	const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
	return QString::fromLatin1(
		QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

OperationJournal::OperationJournal(QString filePath, Clock clock)
: _filePath(std::move(filePath))
, _clock(std::move(clock)) {
	if (!_clock) {
		_clock = [] { return QDateTime::currentMSecsSinceEpoch(); };
	}
}

void OperationJournal::setFilePath(QString filePath) {
	_filePath = std::move(filePath);
}

void OperationJournal::setMaxEntriesForTests(int maxEntries) {
	if (maxEntries > 0) {
		_maxEntries = maxEntries;
	}
}

qint64 OperationJournal::nowMs() const {
	return _clock ? _clock() : QDateTime::currentMSecsSinceEpoch();
}

QString OperationJournal::MakeKey(
		const QString &profileId,
		const QString &accountId,
		const QString &clientRequestId) {
	return profileId + QLatin1Char('\n') + accountId + QLatin1Char('\n') + clientRequestId;
}

bool OperationJournal::load() {
	_entries.clear();
	if (_filePath.isEmpty()) {
		return false;
	}
	QFile file(_filePath);
	if (!file.exists()) {
		return true;
	}
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}

	QJsonParseError err;
	const auto doc = QJsonDocument::fromJson(file.readAll(), &err);
	file.close();
	if (err.error != QJsonParseError::NoError || !doc.isObject()) {
		return false;
	}

	const auto now = nowMs();
	bool modified = false;
	const auto arr = doc.object().value(u"entries"_q).toArray();
	for (const auto &item : arr) {
		if (!item.isObject()) {
			continue;
		}
		const auto obj = item.toObject();
		JournalEntry e;
		e.clientRequestId = obj.value(u"client_request_id"_q).toString();
		e.profileId = obj.value(u"profile_id"_q).toString();
		e.accountId = obj.value(u"account_id"_q).toString();
		bool peerOk = false;
		e.peerId = obj.value(u"chat_id"_q).toString().toULongLong(&peerOk);
		e.requestHash = obj.value(u"request_hash"_q).toString();
		e.fileSha256 = obj.value(u"file_sha256"_q).toString();
		e.operationId = obj.value(u"operation_id"_q).toString();
		e.state = OperationStateFromString(obj.value(u"state"_q).toString());
		e.dispatchPhase = DispatchPhaseFromString(
			obj.value(u"dispatch_phase"_q).toString());
		e.serverMessageId = obj.value(u"server_message_id"_q).toInteger(0);
		e.errorCode = obj.value(u"error_code"_q).toString();
		e.errorMessage = obj.value(u"error_message"_q).toString();
		e.createdAtMs = obj.value(u"created_at_ms"_q).toInteger(0);
		e.updatedAtMs = obj.value(u"updated_at_ms"_q).toInteger(0);
		e.completedAtMs = obj.value(u"completed_at_ms"_q).toInteger(0);

		if (e.clientRequestId.isEmpty()
			|| e.profileId.isEmpty()
			|| e.accountId.isEmpty()
			|| !peerOk
			|| e.operationId.isEmpty()
			|| e.createdAtMs <= 0) {
			modified = true;
			continue;
		}
		if ((now - e.createdAtMs) >= kTtlMs) {
			modified = true;
			continue;
		}

		// Crash recovery: unfinished operations must never re-send automatically
		if (!IsTerminalOperationState(e.state)) {
			if (e.dispatchPhase == DispatchPhase::Dispatched) {
				e.state = OperationState::Unknown;
				e.errorCode = u"delivery_unknown"_q;
				e.errorMessage = u"Interrupted after dispatch; delivery status is unknown"_q;
			} else {
				e.state = OperationState::Cancelled;
				e.errorCode = u"interrupted_before_dispatch"_q;
				e.errorMessage = u"Interrupted before dispatch"_q;
			}
			e.updatedAtMs = now;
			e.completedAtMs = now;
			modified = true;
		}

		_entries.insert(MakeKey(e.profileId, e.accountId, e.clientRequestId), std::move(e));
	}

	if (modified) {
		return save();
	}
	return true;
}

bool OperationJournal::save() const {
	if (_filePath.isEmpty()) {
		return false;
	}
	const QFileInfo info(_filePath);
	if (!QDir().mkpath(info.absolutePath())) {
		return false;
	}

	QJsonArray arr;
	for (auto it = _entries.cbegin(); it != _entries.cend(); ++it) {
		const auto &e = it.value();
		QJsonObject obj;
		obj[u"client_request_id"_q] = e.clientRequestId;
		obj[u"profile_id"_q] = e.profileId;
		obj[u"account_id"_q] = e.accountId;
		obj[u"chat_id"_q] = QString::number(e.peerId);
		obj[u"request_hash"_q] = e.requestHash;
		if (!e.fileSha256.isEmpty()) {
			obj[u"file_sha256"_q] = e.fileSha256;
		}
		obj[u"operation_id"_q] = e.operationId;
		obj[u"state"_q] = OperationStateToString(e.state);
		obj[u"dispatch_phase"_q] = DispatchPhaseToString(e.dispatchPhase);
		if (e.serverMessageId > 0) {
			obj[u"server_message_id"_q] = e.serverMessageId;
		}
		if (!e.errorCode.isEmpty()) {
			obj[u"error_code"_q] = e.errorCode;
		}
		if (!e.errorMessage.isEmpty()) {
			obj[u"error_message"_q] = e.errorMessage;
		}
		obj[u"created_at_ms"_q] = e.createdAtMs;
		obj[u"updated_at_ms"_q] = e.updatedAtMs;
		if (e.completedAtMs > 0) {
			obj[u"completed_at_ms"_q] = e.completedAtMs;
		}
		arr.append(obj);
	}

	QJsonObject root;
	root[u"version"_q] = 1;
	root[u"entries"_q] = arr;

	QSaveFile file(_filePath);
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	const auto bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
	if (file.write(bytes) != bytes.size()) {
		file.cancelWriting();
		return false;
	}
	return file.commit();
}

void OperationJournal::pruneExpired() {
	const auto now = nowMs();
	bool removed = false;
	for (auto it = _entries.begin(); it != _entries.end();) {
		if ((now - it->createdAtMs) >= kTtlMs) {
			it = _entries.erase(it);
			removed = true;
		} else {
			++it;
		}
	}
	if (removed && !_filePath.isEmpty()) {
		save();
	}
}

base::expected<std::optional<JournalEntry>, JournalError> OperationJournal::lookupOrCheckConflict(
		const Principal &principal,
		const QString &clientRequestId,
		const QString &requestHash) {
	pruneExpired();

	const auto key = MakeKey(
		principal.profileId,
		principal.accountId,
		clientRequestId);
	const auto it = _entries.constFind(key);
	if (it != _entries.cend()) {
		if (it->requestHash != requestHash) {
			return base::make_unexpected(JournalError{
				.code = u"conflict"_q,
				.message = u"client_request_id already exists with different parameters"_q,
				.httpStatus = 409,
			});
		}
		return std::optional<JournalEntry>(*it);
	}

	if (int(_entries.size()) >= _maxEntries) {
		return base::make_unexpected(JournalError{
			.code = u"journal_full"_q,
			.message = u"Idempotency journal limit (10,000 keys) reached"_q,
			.httpStatus = 429,
		});
	}

	return std::optional<JournalEntry>();
}

base::expected<void, JournalError> OperationJournal::reserve(JournalEntry entry) {
	pruneExpired();

	const auto key = MakeKey(
		entry.profileId,
		entry.accountId,
		entry.clientRequestId);
	const auto existingIt = _entries.constFind(key);
	if (existingIt == _entries.cend() && int(_entries.size()) >= _maxEntries) {
		return base::make_unexpected(JournalError{
			.code = u"journal_full"_q,
			.message = u"Idempotency journal limit reached"_q,
			.httpStatus = 429,
		});
	}

	const auto backup = (existingIt != _entries.cend())
		? std::optional<JournalEntry>(*existingIt)
		: std::nullopt;
	_entries.insert(key, entry);
	if (!save()) {
		if (backup) {
			_entries.insert(key, *backup);
		} else {
			_entries.remove(key);
		}
		return base::make_unexpected(JournalError{
			.code = u"journal_io_error"_q,
			.message = u"Failed to persist idempotency journal reservation"_q,
			.httpStatus = 500,
		});
	}
	return {};
}

bool OperationJournal::updateFileSha256AndMarkDispatched(
		const Principal &principal,
		const QString &clientRequestId,
		const QString &fileSha256) {
	const auto key = MakeKey(
		principal.profileId,
		principal.accountId,
		clientRequestId);
	const auto it = _entries.find(key);
	if (it == _entries.end()) {
		return false;
	}
	const auto prev = *it;
	it->fileSha256 = fileSha256;
	it->dispatchPhase = DispatchPhase::Dispatched;
	it->state = OperationState::Running;
	it->updatedAtMs = nowMs();
	if (!save()) {
		*it = prev;
		return false;
	}
	return true;
}

bool OperationJournal::recordTerminal(
		const Principal &principal,
		const QString &clientRequestId,
		OperationState state,
		qint64 serverMessageId,
		const QString &errorCode,
		const QString &errorMessage) {
	const auto key = MakeKey(
		principal.profileId,
		principal.accountId,
		clientRequestId);
	const auto it = _entries.find(key);
	if (it == _entries.end()) {
		return false;
	}
	const auto now = nowMs();
	it->state = state;
	it->serverMessageId = serverMessageId;
	it->errorCode = errorCode;
	it->errorMessage = errorMessage;
	it->updatedAtMs = now;
	it->completedAtMs = now;
	return save();
}

std::optional<JournalEntry> OperationJournal::findByOperationId(
		const Principal &principal,
		const QString &operationId) const {
	for (auto it = _entries.cbegin(); it != _entries.cend(); ++it) {
		if (it->operationId == operationId
			&& it->profileId == principal.profileId
			&& it->accountId == principal.accountId) {
			return *it;
		}
	}
	return std::nullopt;
}

void OperationJournal::onProfileRevoked(const QString &profileId) {
	if (profileId.isEmpty()) {
		return;
	}
	bool removed = false;
	for (auto it = _entries.begin(); it != _entries.end();) {
		if (it->profileId == profileId) {
			it = _entries.erase(it);
			removed = true;
		} else {
			++it;
		}
	}
	if (removed && !_filePath.isEmpty()) {
		save();
	}
}

} // namespace AgentBridge
