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

struct AgentUploadOutcome {
	bool ok = false;
	qint64 serverMessageId = 0;
	QString errorCode;
	QString errorMessage;
};

class AgentUploads final {
public:
	static Fn<void()> SendStagedFile(
		not_null<Main::Session*> session,
		PeerId peerId,
		const QString &stagedPath,
		const QString &kind,
		const QString &caption,
		qint64 replyTo,
		Fn<void(AgentUploadOutcome)> done);
};

} // namespace Api
