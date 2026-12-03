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

#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <optional>
#include <vector>

namespace AgentBridge {

struct CloudMediaRef {
	QString kind;
	bool downloadable = false;
	QString fileName;
	QString mimeType;
	qint64 size = 0;

	[[nodiscard]] QJsonObject toJson() const;
};

struct CloudMessage {
	qint64 id = 0;
	qint64 date = 0;
	bool out = false;
	bool service = false;
	bool empty = false;
	QString text;
	QString fromId;
	QString fromName;
	QString fromUsername;
	QString chatId;
	qint64 replyToId = 0;
	qint64 topicId = 0;
	bool hasMedia = false;
	std::optional<CloudMediaRef> media;

	[[nodiscard]] QJsonObject toJson() const;
};

struct CloudCursor {
	QString profileId;
	QString accountId;
	QString peerId;
	QString kind;
	QString normalizedQuery;
	qint64 offsetId = 0;
	qint64 upperBoundId = 0;
	qint64 issuedAtMs = 0;
};

class CursorCodec final {
public:
	static constexpr qint64 kCursorTtlMs = 24LL * 60 * 60 * 1000;

	explicit CursorCodec(QByteArray secretKey = {});

	[[nodiscard]] QString encode(const CloudCursor &cursor) const;
	[[nodiscard]] base::expected<CloudCursor, QString> decode(
		const QString &token,
		const QString &expectedProfileId,
		const QString &expectedAccountId,
		const QString &expectedPeerId,
		const QString &expectedKind,
		const QString &expectedQuery,
		qint64 nowMs) const;

private:
	QByteArray _secretKey;
};

struct CloudPageResult {
	QString chatId;
	QString relatedChatId;
	std::vector<CloudMessage> messages;
	QString nextCursor;
	bool exhausted = false;
	bool completeHistory = false;

	[[nodiscard]] QJsonObject toJson() const;
};

[[nodiscard]] QString NormalizeSearchQuery(const QString &query);

[[nodiscard]] base::expected<CloudPageResult, QString> BuildCloudPage(
	const std::vector<CloudMessage> &rpcMessages,
	const std::optional<CloudCursor> &previousCursor,
	const Principal &principal,
	const QString &peerIdStr,
	const QString &kind,
	const QString &normalizedQuery,
	const QString &relatedChatId,
	const CursorCodec &codec,
	qint64 nowMs);

} // namespace AgentBridge
