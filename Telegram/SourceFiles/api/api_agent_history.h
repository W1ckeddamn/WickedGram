/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#pragma once

#include "agent_bridge/agent_serialization.h"
#include "base/basic_types.h"
#include "data/data_peer_id.h"

#include <QtCore/QString>
#include <vector>

namespace Main {
class Session;
} // namespace Main

namespace Api {

struct AgentHistoryResult {
	bool ok = false;
	QString errorCode;
	QString errorMessage;
	int retryAfterSeconds = 0;
	QString relatedChatId;
	std::vector<AgentBridge::CloudMessage> messages;
};

class AgentHistory final {
public:
	static Fn<void()> FetchHistory(
		not_null<Main::Session*> session,
		PeerId peerId,
		qint64 offsetId,
		int limit,
		Fn<void(AgentHistoryResult)> done);

	static Fn<void()> SearchMessages(
		not_null<Main::Session*> session,
		PeerId peerId,
		const QString &query,
		qint64 offsetId,
		int limit,
		Fn<void(AgentHistoryResult)> done);
};

} // namespace Api
