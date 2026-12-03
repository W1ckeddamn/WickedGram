/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/
#include "agent_bridge/agent_serialization.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonParseError>
#include <QtCore/QMessageAuthenticationCode>
#include <QtCore/QRandomGenerator>
#include <algorithm>

namespace AgentBridge {
namespace {

bool ConstantTimeEquals(const QByteArray &a, const QByteArray &b) {
	if (a.size() != b.size()) {
		return false;
	}
	unsigned char diff = 0;
	for (auto i = 0; i < a.size(); ++i) {
		diff |= static_cast<unsigned char>(a[i] ^ b[i]);
	}
	return diff == 0;
}

QByteArray GenerateRandomKey() {
	QByteArray key(32, Qt::Uninitialized);
	auto *rng = QRandomGenerator::system();
	for (auto i = 0; i < 32; i += 4) {
		const auto val = rng->generate();
		key[i] = static_cast<char>((val >> 24) & 0xff);
		key[i + 1] = static_cast<char>((val >> 16) & 0xff);
		key[i + 2] = static_cast<char>((val >> 8) & 0xff);
		key[i + 3] = static_cast<char>(val & 0xff);
	}
	return key;
}

} // namespace

QJsonObject CloudMediaRef::toJson() const {
	QJsonObject obj;
	obj[u"kind"_q] = kind;
	obj[u"downloadable"_q] = downloadable;
	if (!fileName.isEmpty()) {
		obj[u"file_name"_q] = fileName;
	}
	if (!mimeType.isEmpty()) {
		obj[u"mime_type"_q] = mimeType;
	}
	if (size > 0) {
		obj[u"size"_q] = size;
	}
	return obj;
}

QJsonObject CloudMessage::toJson() const {
	QJsonObject obj;
	obj[u"id"_q] = id;
	obj[u"date"_q] = date;
	obj[u"out"_q] = out;
	obj[u"service"_q] = service;
	obj[u"empty"_q] = empty;
	obj[u"text"_q] = text;
	obj[u"chat_id"_q] = chatId;
	if (!fromId.isEmpty()) {
		obj[u"from_id"_q] = fromId;
	}
	if (!fromName.isEmpty()) {
		obj[u"from_name"_q] = fromName;
	}
	if (!fromUsername.isEmpty()) {
		obj[u"from_username"_q] = fromUsername;
	}
	if (replyToId > 0) {
		obj[u"reply_to_id"_q] = replyToId;
	}
	if (topicId > 0) {
		obj[u"topic_id"_q] = topicId;
	}
	obj[u"has_media"_q] = hasMedia;
	if (media) {
		obj[u"media"_q] = media->toJson();
	}
	return obj;
}

CursorCodec::CursorCodec(QByteArray secretKey)
: _secretKey(secretKey.isEmpty() ? GenerateRandomKey() : std::move(secretKey)) {
}

QString CursorCodec::encode(const CloudCursor &cursor) const {
	QJsonObject obj;
	obj[u"p"_q] = cursor.profileId;
	obj[u"a"_q] = cursor.accountId;
	obj[u"c"_q] = cursor.peerId;
	obj[u"k"_q] = cursor.kind;
	obj[u"q"_q] = cursor.normalizedQuery;
	obj[u"o"_q] = cursor.offsetId;
	obj[u"u"_q] = cursor.upperBoundId;
	obj[u"t"_q] = cursor.issuedAtMs;

	const auto payloadBytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
	const auto payloadB64 = payloadBytes.toBase64(
		QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	const auto sig = QMessageAuthenticationCode::hash(
		payloadB64,
		_secretKey,
		QCryptographicHash::Sha256);
	const auto sigB64 = sig.toBase64(
		QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	return QString::fromLatin1(payloadB64 + '.' + sigB64);
}

base::expected<CloudCursor, QString> CursorCodec::decode(
		const QString &token,
		const QString &expectedProfileId,
		const QString &expectedAccountId,
		const QString &expectedPeerId,
		const QString &expectedKind,
		const QString &expectedQuery,
		qint64 nowMs) const {
	const auto trimmed = token.trimmed();
	const auto dotIdx = trimmed.indexOf(QLatin1Char('.'));
	if (dotIdx <= 0 || dotIdx + 1 >= trimmed.size()
		|| trimmed.indexOf(QLatin1Char('.'), dotIdx + 1) != -1) {
		return base::make_unexpected(u"invalid_cursor"_q);
	}

	const auto payloadB64 = trimmed.left(dotIdx).toLatin1();
	const auto sigB64 = trimmed.mid(dotIdx + 1).toLatin1();

	const auto providedSig = QByteArray::fromBase64(
		sigB64,
		QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	const auto expectedSig = QMessageAuthenticationCode::hash(
		payloadB64,
		_secretKey,
		QCryptographicHash::Sha256);

	if (providedSig.size() != expectedSig.size()
		|| !ConstantTimeEquals(providedSig, expectedSig)) {
		return base::make_unexpected(u"invalid_cursor"_q);
	}

	const auto payloadBytes = QByteArray::fromBase64(
		payloadB64,
		QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
	QJsonParseError err;
	const auto doc = QJsonDocument::fromJson(payloadBytes, &err);
	if (err.error != QJsonParseError::NoError || !doc.isObject()) {
		return base::make_unexpected(u"invalid_cursor"_q);
	}

	const auto obj = doc.object();
	CloudCursor cursor;
	cursor.profileId = obj.value(u"p"_q).toString();
	cursor.accountId = obj.value(u"a"_q).toString();
	cursor.peerId = obj.value(u"c"_q).toString();
	cursor.kind = obj.value(u"k"_q).toString();
	cursor.normalizedQuery = obj.value(u"q"_q).toString();
	cursor.offsetId = obj.value(u"o"_q).toInteger(0);
	cursor.upperBoundId = obj.value(u"u"_q).toInteger(0);
	cursor.issuedAtMs = obj.value(u"t"_q).toInteger(0);

	if (cursor.profileId != expectedProfileId
		|| cursor.accountId != expectedAccountId
		|| cursor.peerId != expectedPeerId
		|| cursor.kind != expectedKind
		|| cursor.normalizedQuery != expectedQuery
		|| cursor.offsetId <= 0
		|| cursor.upperBoundId < cursor.offsetId
		|| cursor.issuedAtMs <= 0) {
		return base::make_unexpected(u"invalid_cursor"_q);
	}

	if (nowMs < cursor.issuedAtMs
		|| (nowMs - cursor.issuedAtMs) >= kCursorTtlMs) {
		return base::make_unexpected(u"cursor_expired"_q);
	}

	return cursor;
}

QJsonObject CloudPageResult::toJson() const {
	QJsonObject obj;
	obj[u"source"_q] = u"telegram"_q;
	obj[u"chat_id"_q] = chatId;
	if (!relatedChatId.isEmpty()) {
		obj[u"related_chat_id"_q] = relatedChatId;
	}
	QJsonArray arr;
	for (const auto &msg : messages) {
		arr.append(msg.toJson());
	}
	obj[u"count"_q] = arr.size();
	obj[u"messages"_q] = arr;
	if (nextCursor.isEmpty()) {
		obj[u"next_cursor"_q] = QJsonValue(QJsonValue::Null);
	} else {
		obj[u"next_cursor"_q] = nextCursor;
	}
	obj[u"exhausted"_q] = exhausted;
	obj[u"complete_history"_q] = completeHistory;
	return obj;
}

QString NormalizeSearchQuery(const QString &query) {
	return query.trimmed();
}

base::expected<CloudPageResult, QString> BuildCloudPage(
		const std::vector<CloudMessage> &rpcMessages,
		const std::optional<CloudCursor> &previousCursor,
		const Principal &principal,
		const QString &peerIdStr,
		const QString &kind,
		const QString &normalizedQuery,
		const QString &relatedChatId,
		const CursorCodec &codec,
		qint64 nowMs) {
	CloudPageResult result;
	result.chatId = peerIdStr;
	result.relatedChatId = relatedChatId;
	result.completeHistory = false;

	qint64 minRawPositiveId = 0;
	qint64 maxRawPositiveId = 0;
	bool hasPositive = false;

	for (const auto &msg : rpcMessages) {
		if (msg.id <= 0) {
			continue;
		}
		if (!hasPositive) {
			minRawPositiveId = msg.id;
			maxRawPositiveId = msg.id;
			hasPositive = true;
		} else {
			minRawPositiveId = std::min(minRawPositiveId, msg.id);
			maxRawPositiveId = std::max(maxRawPositiveId, msg.id);
		}
		if (previousCursor) {
			if (msg.id >= previousCursor->offsetId
				|| msg.id > previousCursor->upperBoundId) {
				continue;
			}
		}
		result.messages.push_back(msg);
	}

	if (!hasPositive) {
		result.exhausted = true;
		result.nextCursor = QString();
		return result;
	}

	if (previousCursor && minRawPositiveId >= previousCursor->offsetId) {
		return base::make_unexpected(u"pagination_stalled"_q);
	}

	std::sort(
		result.messages.begin(),
		result.messages.end(),
		[](const CloudMessage &a, const CloudMessage &b) {
			if (a.date != b.date) {
				return a.date < b.date;
			}
			return a.id < b.id;
		});

	result.exhausted = false;
	result.nextCursor = codec.encode(CloudCursor{
		.profileId = principal.profileId,
		.accountId = principal.accountId,
		.peerId = peerIdStr,
		.kind = kind,
		.normalizedQuery = normalizedQuery,
		.offsetId = minRawPositiveId,
		.upperBoundId = previousCursor
			? previousCursor->upperBoundId
			: maxRawPositiveId,
		.issuedAtMs = nowMs,
	});
	return result;
}

} // namespace AgentBridge
