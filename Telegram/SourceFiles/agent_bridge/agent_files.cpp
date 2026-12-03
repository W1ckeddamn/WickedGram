/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#include "agent_bridge/agent_files.h"

#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>

namespace AgentBridge {

bool IsValidUuid(const QString &value) {
	static const auto kUuidRegex = QRegularExpression(
		u"^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"_q);
	return kUuidRegex.match(value.trimmed()).hasMatch();
}

base::expected<void, Storage::AgentFileError> ValidateDownloadMedia(
		const DownloadMediaCheck &info) {
	if (!info.exists) {
		return base::make_unexpected(Storage::AgentFileError{
			.code = u"not_found"_q,
			.message = u"Message not found"_q,
		});
	}
	if (info.protectedContent || info.viewOnce) {
		return base::make_unexpected(Storage::AgentFileError{
			.code = u"protected_content"_q,
			.message = u"Protected or self-destructing media cannot be downloaded"_q,
		});
	}
	if (!info.mediaMatchesKind) {
		return base::make_unexpected(Storage::AgentFileError{
			.code = u"unsupported_media"_q,
			.message = u"Message does not contain requested downloadable media"_q,
		});
	}
	if (info.expectedSize > Storage::AgentFileStaging::kMaxFileBytes) {
		return base::make_unexpected(Storage::AgentFileError{
			.code = u"file_too_large"_q,
			.message = u"Attachment exceeds 50 MiB limit"_q,
		});
	}
	return {};
}

bool FinalizeDownloadPart(
		OperationManager &operations,
		Storage::AgentFileStaging &staging,
		const QString &operationId,
		const Principal &principal,
		uint64 peerId,
		const QString &partPath,
		const QString &fileName,
		const QString &mimeType,
		qint64 expectedSize) {
	if (!operations.isActive(operationId)) {
		staging.removePartFile(partPath);
		return false;
	}

	const auto published = staging.publishDownloadedPart(
		principal.profileId,
		principal.accountId,
		peerId,
		partPath,
		fileName,
		mimeType,
		expectedSize);
	if (!published) {
		operations.fail(
			operationId,
			published.error().code,
			published.error().message);
		return false;
	}

	QJsonObject result;
	result[u"artifact"_q] = published->toJson();
	return operations.complete(operationId, std::move(result));
}

bool CompleteSendOperation(
		OperationManager &operations,
		OperationJournal &journal,
		Storage::AgentFileStaging &staging,
		const QString &operationId,
		const Principal &principal,
		const QString &clientRequestId,
		const QString &stagedPath,
		qint64 serverMessageId) {
	if (serverMessageId <= 0) {
		return false;
	}
	staging.removeStagedFile(stagedPath);

	if (!operations.isActive(operationId)) {
		return false;
	}

	QJsonObject result;
	result[u"server_message_id"_q] = serverMessageId;
	result[u"accepted_by_telegram"_q] = true;
	result[u"client_request_id"_q] = clientRequestId;

	const auto completed = operations.complete(operationId, std::move(result));
	journal.recordTerminal(
		principal,
		clientRequestId,
		completed ? OperationState::Succeeded : OperationState::Failed,
		completed ? serverMessageId : 0,
		completed ? QString() : u"result_too_large"_q,
		completed ? QString() : u"Result exceeded 4 MiB limit"_q);
	return completed;
}

} // namespace AgentBridge
