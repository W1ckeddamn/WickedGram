/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#include "agent_bridge/agent_operations.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonDocument>
#include <QtCore/QRandomGenerator>
#include <algorithm>
#include <limits>

namespace AgentBridge {
namespace {

bool IsFileOperation(OperationKind kind) {
	return (kind == OperationKind::FileDownload)
		|| (kind == OperationKind::FileSend);
}

int DefaultTimeoutForKind(OperationKind kind) {
	return IsFileOperation(kind)
		? OperationManager::kFileTimeoutMs
		: OperationManager::kReadTimeoutMs;
}

} // namespace

QString OperationKindToString(OperationKind kind) {
	switch (kind) {
	case OperationKind::HistoryRead: return u"history.read"_q;
	case OperationKind::MessagesSearch: return u"messages.search"_q;
	case OperationKind::FileDownload: return u"files.download"_q;
	case OperationKind::FileSend: return u"files.send"_q;
	}
	return u"unknown"_q;
}

bool IsWriteOperation(OperationKind kind) {
	return kind == OperationKind::FileSend;
}

QString OperationStateToString(OperationState state) {
	switch (state) {
	case OperationState::Queued: return u"queued"_q;
	case OperationState::Running: return u"running"_q;
	case OperationState::Succeeded: return u"succeeded"_q;
	case OperationState::Failed: return u"failed"_q;
	case OperationState::Cancelled: return u"cancelled"_q;
	case OperationState::Unknown: return u"unknown"_q;
	}
	return u"unknown"_q;
}

bool IsTerminalOperationState(OperationState state) {
	return state != OperationState::Queued
		&& state != OperationState::Running;
}

QJsonObject OperationRecord::toJson() const {
	QJsonObject obj;
	obj[u"status"_q] = u"ok"_q;
	obj[u"operation_id"_q] = id;
	obj[u"kind"_q] = OperationKindToString(kind);
	obj[u"state"_q] = OperationStateToString(state);
	obj[u"created_at_ms"_q] = createdAtMs;
	obj[u"updated_at_ms"_q] = updatedAtMs;
	if (completedAtMs > 0) {
		obj[u"completed_at_ms"_q] = completedAtMs;
	}
	if (progress) {
		QJsonObject pObj;
		pObj[u"processed"_q] = progress->processed;
		pObj[u"total"_q] = progress->total;
		obj[u"progress"_q] = pObj;
	}
	if (resultExpired) {
		obj[u"result_expired"_q] = true;
	}
	if (serverMessageId > 0) {
		obj[u"server_message_id"_q] = serverMessageId;
	}
	if (state == OperationState::Succeeded && !resultExpired) {
		obj[u"result"_q] = result;
	}
	if (error) {
		QJsonObject eObj;
		eObj[u"code"_q] = error->code;
		eObj[u"message"_q] = error->message;
		if (error->retryAfterSeconds > 0) {
			eObj[u"retry_after_seconds"_q] = error->retryAfterSeconds;
		}
		obj[u"error"_q] = eObj;
	}
	return obj;
}

OperationManager::OperationManager(Clock clock)
: _clock(std::move(clock)) {
	if (!_clock) {
		_clock = [] { return QDateTime::currentMSecsSinceEpoch(); };
	}
}

qint64 OperationManager::nowMs() const {
	return _clock ? _clock() : QDateTime::currentMSecsSinceEpoch();
}

QString OperationManager::GenerateOperationId() {
	auto id = u"op_"_q;
	auto *rng = QRandomGenerator::system();
	for (auto i = 0; i < 3; ++i) {
		id += QString::number(rng->generate(), 16).rightJustified(8, '0');
	}
	return id;
}

base::expected<QString, OperationError> OperationManager::create(
		OperationCreateParams params) {
	checkTimeouts();
	pruneExpired();

	if (!params.principal.valid()) {
		return base::make_unexpected(OperationError{
			.code = u"account_inactive"_q,
			.message = u"Principal is not valid"_q,
		});
	}

	if (activeCountForProfile(params.principal.profileId) >= kMaxActivePerProfile) {
		return base::make_unexpected(OperationError{
			.code = u"busy"_q,
			.message = u"Profile active operation limit (8) reached"_q,
			.retryAfterSeconds = 1,
		});
	}

	if (totalActiveCount() >= kMaxActiveTotal) {
		return base::make_unexpected(OperationError{
			.code = u"busy"_q,
			.message = u"Global active operation limit (32) reached"_q,
			.retryAfterSeconds = 2,
		});
	}

	const auto now = nowMs();
	auto id = GenerateOperationId();
	while (_entries.contains(id)) {
		id = GenerateOperationId();
	}

	Entry entry;
	entry.onCancel = std::move(params.onCancel);
	entry.record.id = id;
	entry.record.principal = std::move(params.principal);
	entry.record.kind = params.kind;
	entry.record.state = OperationState::Queued;
	entry.record.dispatchPhase = DispatchPhase::BeforeDispatch;
	entry.record.peerId = params.peerId;
	entry.record.requiredPermission = params.requiredPermission;
	entry.record.createdAtMs = now;
	entry.record.updatedAtMs = now;
	entry.record.timeoutMs = (params.timeoutMs > 0)
		? params.timeoutMs
		: DefaultTimeoutForKind(entry.record.kind);

	_entries.insert(id, std::move(entry));
	return id;
}

bool OperationManager::markRunning(
		const QString &operationId,
		DispatchPhase phase) {
	const auto it = _entries.find(operationId);
	if (it == _entries.end() || IsTerminalOperationState(it->record.state)) {
		return false;
	}
	it->record.state = OperationState::Running;
	if (phase == DispatchPhase::Dispatched) {
		it->record.dispatchPhase = DispatchPhase::Dispatched;
	}
	it->record.updatedAtMs = nowMs();
	return true;
}

bool OperationManager::markDispatched(const QString &operationId) {
	const auto it = _entries.find(operationId);
	if (it == _entries.end() || IsTerminalOperationState(it->record.state)) {
		return false;
	}
	it->record.dispatchPhase = DispatchPhase::Dispatched;
	it->record.updatedAtMs = nowMs();
	return true;
}

bool OperationManager::updateProgress(
		const QString &operationId,
		qint64 processed,
		qint64 total) {
	const auto it = _entries.find(operationId);
	if (it == _entries.end() || IsTerminalOperationState(it->record.state)) {
		return false;
	}
	it->record.progress = OperationProgress{
		.processed = processed,
		.total = total,
	};
	it->record.updatedAtMs = nowMs();
	return true;
}

bool OperationManager::complete(
		const QString &operationId,
		QJsonObject result) {
	const auto it = _entries.find(operationId);
	if (it == _entries.end() || IsTerminalOperationState(it->record.state)) {
		return false;
	}
	const auto now = nowMs();
	it->record.state = OperationState::Succeeded;
	it->record.result = std::move(result);
	it->record.error.reset();
	it->record.updatedAtMs = now;
	it->record.completedAtMs = now;

	const auto serialized = QJsonDocument(it->record.toJson()).toJson(
		QJsonDocument::Compact);
	if (serialized.size() > kMaxResultJsonBytes) {
		it->record.state = OperationState::Failed;
		it->record.result = QJsonObject();
		it->record.error = OperationError{
			.code = u"result_too_large"_q,
			.message = u"Operation result exceeds 4 MiB JSON limit"_q,
		};
		it->onCancel = nullptr;
		return false;
	}

	it->onCancel = nullptr;
	return true;
}

bool OperationManager::fail(
		const QString &operationId,
		const QString &code,
		const QString &message,
		int retryAfterSeconds) {
	const auto it = _entries.find(operationId);
	if (it == _entries.end() || IsTerminalOperationState(it->record.state)) {
		return false;
	}
	const auto now = nowMs();
	it->record.state = OperationState::Failed;
	it->record.result = QJsonObject();
	it->record.error = OperationError{
		.code = code,
		.message = message,
		.retryAfterSeconds = retryAfterSeconds,
	};
	it->record.updatedAtMs = now;
	it->record.completedAtMs = now;
	it->onCancel = nullptr;
	return true;
}

base::expected<OperationManager::Entry*, OperationLookupError> OperationManager::resolveAuthorizedEntry(
		const Principal &principal,
		const QString &operationId,
		const Policy &policy,
		const QString &activeAccountId) {
	checkTimeouts();
	pruneExpired();

	if (!principal.valid()
		|| activeAccountId.isEmpty()
		|| principal.accountId != activeAccountId) {
		return base::make_unexpected(OperationLookupError::AccountInactive);
	}

	const auto *profile = policy.profileById(principal.profileId);
	if (!profile || !profile->enabled) {
		return base::make_unexpected(OperationLookupError::ProfileDisabled);
	}

	const auto it = _entries.find(operationId);
	if (it == _entries.end() || it->record.principal != principal) {
		return base::make_unexpected(OperationLookupError::NotFound);
	}

	if (it->record.peerId != 0 && it->record.requiredPermission) {
		if (!policy.hasChatAccess(principal, it->record.peerId)) {
			return base::make_unexpected(OperationLookupError::NotFound);
		}
		if (!policy.authorize(
				principal,
				it->record.peerId,
				*it->record.requiredPermission)) {
			return base::make_unexpected(OperationLookupError::PermissionDenied);
		}
	}

	return &it.value();
}

base::expected<OperationRecord, OperationLookupError> OperationManager::snapshot(
		const Principal &principal,
		const QString &operationId,
		const Policy &policy,
		const QString &activeAccountId) {
	const auto resolved = resolveAuthorizedEntry(
		principal,
		operationId,
		policy,
		activeAccountId);
	if (!resolved) {
		return base::make_unexpected(resolved.error());
	}
	return (*resolved)->record;
}

base::expected<OperationRecord, OperationLookupError> OperationManager::cancel(
		const Principal &principal,
		const QString &operationId,
		const Policy &policy,
		const QString &activeAccountId) {
	const auto resolved = resolveAuthorizedEntry(
		principal,
		operationId,
		policy,
		activeAccountId);
	if (!resolved) {
		return base::make_unexpected(resolved.error());
	}

	auto *entry = *resolved;
	if (IsTerminalOperationState(entry->record.state)) {
		return entry->record;
	}

	const auto now = nowMs();
	if (entry->record.dispatchPhase == DispatchPhase::Dispatched
		&& IsWriteOperation(entry->record.kind)) {
		entry->record.state = OperationState::Unknown;
		entry->record.error = OperationError{
			.code = u"delivery_unknown"_q,
			.message = u"Write request already dispatched; delivery status is unknown"_q,
		};
	} else {
		entry->record.state = OperationState::Cancelled;
		entry->record.result = QJsonObject();
		if (entry->onCancel) {
			auto hook = std::move(entry->onCancel);
			entry->onCancel = nullptr;
			hook();
		}
	}
	entry->record.updatedAtMs = now;
	entry->record.completedAtMs = now;
	return entry->record;
}

void OperationManager::checkTimeouts() {
	const auto now = nowMs();
	for (auto it = _entries.begin(); it != _entries.end(); ++it) {
		auto &entry = it.value();
		if (IsTerminalOperationState(entry.record.state)) {
			continue;
		}
		if (now - entry.record.createdAtMs < entry.record.timeoutMs) {
			continue;
		}
		if (entry.record.dispatchPhase == DispatchPhase::Dispatched
			&& IsWriteOperation(entry.record.kind)) {
			entry.record.state = OperationState::Unknown;
			entry.record.error = OperationError{
				.code = u"delivery_unknown"_q,
				.message = u"Write operation timed out after dispatch"_q,
			};
		} else {
			entry.record.state = OperationState::Failed;
			entry.record.error = OperationError{
				.code = u"timeout"_q,
				.message = u"Operation timed out"_q,
			};
			if (entry.onCancel) {
				auto hook = std::move(entry.onCancel);
				entry.onCancel = nullptr;
				hook();
			}
		}
		entry.record.result = QJsonObject();
		entry.record.updatedAtMs = now;
		entry.record.completedAtMs = now;
	}
}

void OperationManager::pruneExpired() {
	const auto now = nowMs();
	for (auto it = _entries.begin(); it != _entries.end();) {
		const auto &rec = it->record;
		if (!IsTerminalOperationState(rec.state) || rec.completedAtMs <= 0) {
			++it;
			continue;
		}
		const auto ttl = IsWriteOperation(rec.kind)
			? kWriteRecordTtlMs
			: kReadPayloadTtlMs;
		if (now - rec.completedAtMs >= ttl) {
			it = _entries.erase(it);
		} else {
			++it;
		}
	}
}

void OperationManager::onAccountDeactivated(const QString &accountId) {
	if (accountId.isEmpty()) {
		return;
	}
	const auto now = nowMs();
	for (auto it = _entries.begin(); it != _entries.end();) {
		auto &entry = it.value();
		if (entry.record.principal.accountId != accountId) {
			++it;
			continue;
		}
		if (!IsTerminalOperationState(entry.record.state)) {
			if (entry.record.dispatchPhase == DispatchPhase::Dispatched
				&& IsWriteOperation(entry.record.kind)) {
				entry.record.state = OperationState::Unknown;
				entry.record.error = OperationError{
					.code = u"delivery_unknown"_q,
					.message = u"Session changed after dispatch; delivery status is unknown"_q,
				};
			} else {
				entry.record.state = OperationState::Cancelled;
				entry.record.result = QJsonObject();
				if (entry.onCancel) {
					auto hook = std::move(entry.onCancel);
					entry.onCancel = nullptr;
					hook();
				}
			}
			entry.record.updatedAtMs = now;
			entry.record.completedAtMs = now;
			++it;
		} else if (!IsWriteOperation(entry.record.kind)) {
			it = _entries.erase(it);
		} else {
			++it;
		}
	}
}

void OperationManager::onProfileRevoked(const QString &profileId) {
	if (profileId.isEmpty()) {
		return;
	}
	const auto now = nowMs();
	for (auto it = _entries.begin(); it != _entries.end();) {
		auto &entry = it.value();
		if (entry.record.principal.profileId != profileId) {
			++it;
			continue;
		}
		if (!IsTerminalOperationState(entry.record.state)) {
			if (entry.record.dispatchPhase == DispatchPhase::Dispatched
				&& IsWriteOperation(entry.record.kind)) {
				entry.record.state = OperationState::Unknown;
				entry.record.error = OperationError{
					.code = u"delivery_unknown"_q,
					.message = u"Profile revoked after dispatch; delivery status is unknown"_q,
				};
				entry.record.updatedAtMs = now;
				entry.record.completedAtMs = now;
				++it;
			} else {
				if (entry.onCancel) {
					auto hook = std::move(entry.onCancel);
					entry.onCancel = nullptr;
					hook();
				}
				it = _entries.erase(it);
			}
		} else {
			it = _entries.erase(it);
		}
	}
}

int OperationManager::activeCountForProfile(const QString &profileId) const {
	auto count = 0;
	for (auto it = _entries.cbegin(); it != _entries.cend(); ++it) {
		const auto &rec = it->record;
		if (!IsTerminalOperationState(rec.state)
			&& rec.principal.profileId == profileId) {
			++count;
		}
	}
	return count;
}

int OperationManager::totalActiveCount() const {
	auto count = 0;
	for (auto it = _entries.cbegin(); it != _entries.cend(); ++it) {
		if (!IsTerminalOperationState(it->record.state)) {
			++count;
		}
	}
	return count;
}

bool OperationManager::isActive(const QString &operationId) const {
	const auto it = _entries.constFind(operationId);
	return (it != _entries.cend()) && !IsTerminalOperationState(it->record.state);
}

int OperationManager::shortestTimeoutRemainingMs() const {
	const auto now = nowMs();
	auto minMs = std::numeric_limits<int>::max();
	for (auto it = _entries.cbegin(); it != _entries.cend(); ++it) {
		if (IsTerminalOperationState(it->record.state)) {
			continue;
		}
		const auto elapsed = now - it->record.createdAtMs;
		const auto remaining = std::max<qint64>(0, it->record.timeoutMs - elapsed);
		if (remaining < minMs) {
			minMs = static_cast<int>(remaining);
		}
	}
	return (minMs == std::numeric_limits<int>::max()) ? -1 : minMs;
}

} // namespace AgentBridge
