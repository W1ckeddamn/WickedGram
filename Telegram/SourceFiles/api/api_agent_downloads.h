/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "data/data_peer_id.h"

#include <QtCore/QString>

namespace Main {
class Session;
} // namespace Main

namespace Api {

struct AgentDownloadOutcome {
	bool ok = false;
	QString errorCode;
	QString errorMessage;
	int retryAfterSeconds = 0;
	QString fileName;
	QString mimeType;
	qint64 expectedSize = 0;
};

class AgentDownloads final {
public:
	static Fn<void()> DownloadAttachment(
		not_null<Main::Session*> session,
		PeerId peerId,
		qint64 messageId,
		const QString &mediaKind,
		const QString &partPath,
		Fn<void(qint64 processed, qint64 total)> onProgress,
		Fn<void(AgentDownloadOutcome)> done);
};

} // namespace Api
