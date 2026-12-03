/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#pragma once

#include "agent_bridge/agent_operation_journal.h"
#include "agent_bridge/agent_operations.h"
#include "agent_bridge/agent_policy.h"
#include "base/basic_types.h"
#include "base/expected.h"
#include "storage/storage_agent_files.h"

#include <QtCore/QString>

namespace AgentBridge {

struct DownloadMediaCheck {
	bool exists = false;
	bool mediaMatchesKind = false;
	bool protectedContent = false;
	bool viewOnce = false;
	qint64 expectedSize = 0;
};

[[nodiscard]] base::expected<void, Storage::AgentFileError> ValidateDownloadMedia(
	const DownloadMediaCheck &info);

[[nodiscard]] bool IsValidUuid(const QString &value);

bool FinalizeDownloadPart(
	OperationManager &operations,
	Storage::AgentFileStaging &staging,
	const QString &operationId,
	const Principal &principal,
	uint64 peerId,
	const QString &partPath,
	const QString &fileName,
	const QString &mimeType,
	qint64 expectedSize);

bool CompleteSendOperation(
	OperationManager &operations,
	OperationJournal &journal,
	Storage::AgentFileStaging &staging,
	const QString &operationId,
	const Principal &principal,
	const QString &clientRequestId,
	const QString &stagedPath,
	qint64 serverMessageId);

} // namespace AgentBridge
