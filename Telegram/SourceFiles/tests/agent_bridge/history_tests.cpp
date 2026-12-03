/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/Wickeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_operations.h"
#include "agent_bridge/agent_policy.h"
#include "agent_bridge/agent_serialization.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <iostream>
#include <vector>

using namespace AgentBridge;

namespace {

CloudMessage makeMsg(qint64 id, qint64 date, const QString &text, bool service = false, bool empty = false) {
	CloudMessage m;
	m.id = id;
	m.date = date;
	m.text = text;
	m.chatId = u"111"_q;
	m.fromId = u"222"_q;
	m.fromName = u"Alice"_q;
	m.service = service;
	m.empty = empty;
	return m;
}

} // namespace

int main(int argc, char *argv[]) {
	QCoreApplication app(argc, argv);

	auto failures = 0;
	const auto check = [&](bool ok, const char *name) {
		if (!ok) {
			std::cerr << "FAIL: " << name << std::endl;
			++failures;
		} else {
			std::cout << "PASS: " << name << std::endl;
		}
	};

	const Principal p1{ u"p1"_q, u"10001"_q };
	const Principal p2{ u"p2"_q, u"10001"_q };
	const CursorCodec codec(QByteArray("0123456789abcdef0123456789abcdef"));
	qint64 nowMs = 1700000000000LL;

	// Test 1: Latest IDs 105..101 -> displayed 101..105, cursor advances to 101 (next page <= 100 without repeating 101)
	QString cursorAfterFirst;
	{
		const std::vector<CloudMessage> rpcPage1 = {
			makeMsg(105, 1005, u"m105"_q),
			makeMsg(104, 1004, u"m104"_q),
			makeMsg(103, 1003, u"m103"_q),
			makeMsg(102, 1002, u"m102"_q),
			makeMsg(101, 1001, u"m101"_q),
		};
		const auto page1 = BuildCloudPage(
			rpcPage1,
			std::nullopt,
			p1,
			u"111"_q,
			u"history"_q,
			QString(),
			QString(),
			codec,
			nowMs);
		check(page1.has_value(), "First cloud page built");
		if (page1) {
			check(page1->messages.size() == 5
				&& page1->messages.front().id == 101
				&& page1->messages.back().id == 105,
				"First page sorted ascending 101..105");
			check(!page1->exhausted && !page1->nextCursor.isEmpty(),
				"First page has next_cursor and exhausted=false");
			check(!page1->completeHistory, "complete_history is false");

			const auto decoded = codec.decode(
				page1->nextCursor, p1.profileId, p1.accountId, u"111"_q, u"history"_q, QString(), nowMs);
			check(decoded.has_value()
				&& decoded->offsetId == 101
				&& decoded->upperBoundId == 105,
				"Cursor encodes offsetId=101 and upperBoundId=105");
			cursorAfterFirst = page1->nextCursor;

			const auto json = page1->toJson();
			check(json.value(u"source"_q).toString() == u"telegram"_q
				&& json.value(u"complete_history"_q).toBool(true) == false,
				"Envelope sets source=telegram and complete_history=false");
		}
	}

	// Test 2: Continuation page does not repeat 101 and excludes newly arrived ID 106
	{
		const auto prev = codec.decode(
			cursorAfterFirst, p1.profileId, p1.accountId, u"111"_q, u"history"_q, QString(), nowMs);
		check(prev.has_value(), "Decode first cursor");

		// Simulate RPC returning 106 (new message), 101 (boundary), 100, 99
		const std::vector<CloudMessage> rpcPage2 = {
			makeMsg(106, 1006, u"new106"_q),
			makeMsg(101, 1001, u"dup101"_q),
			makeMsg(100, 1000, u"m100"_q),
			makeMsg(99, 999, u"m99"_q),
		};
		const auto page2 = BuildCloudPage(
			rpcPage2,
			prev,
			p1,
			u"111"_q,
			u"history"_q,
			QString(),
			QString(),
			codec,
			nowMs);
		check(page2.has_value(), "Second page built");
		if (page2) {
			check(page2->messages.size() == 2
				&& page2->messages[0].id == 99
				&& page2->messages[1].id == 100,
				"Second page excludes 106 and does not repeat 101");
			check(!page2->exhausted && !page2->nextCursor.isEmpty(),
				"Short non-empty page preserves cursor and exhausted=false");
		}
	}

	// Test 3: Empty RPC page sets exhausted=true and next_cursor=null
	{
		const auto prev = codec.decode(
			cursorAfterFirst, p1.profileId, p1.accountId, u"111"_q, u"history"_q, QString(), nowMs);
		const auto emptyPage = BuildCloudPage(
			{},
			prev,
			p1,
			u"111"_q,
			u"history"_q,
			QString(),
			QString(),
			codec,
			nowMs);
		check(emptyPage.has_value()
			&& emptyPage->exhausted
			&& emptyPage->nextCursor.isEmpty(),
			"Empty RPC page marks exhausted=true and clears next_cursor");
		if (emptyPage) {
			const auto j = emptyPage->toJson();
			check(j.value(u"next_cursor"_q).isNull(),
				"Empty page serializes next_cursor as null");
		}
	}

	// Test 4: Pagination stall detection (min ID >= previous offsetId)
	{
		const auto prev = codec.decode(
			cursorAfterFirst, p1.profileId, p1.accountId, u"111"_q, u"history"_q, QString(), nowMs);
		const std::vector<CloudMessage> stalledRpc = {
			makeMsg(101, 1001, u"stalled"_q),
		};
		const auto stalled = BuildCloudPage(
			stalledRpc,
			prev,
			p1,
			u"111"_q,
			u"history"_q,
			QString(),
			QString(),
			codec,
			nowMs);
		check(!stalled.has_value() && stalled.error() == u"pagination_stalled"_q,
			"No boundary progress returns pagination_stalled");
	}

	// Test 5: Cursor tampering & expiration checks
	{
		const auto searchCursor = codec.encode({
			.profileId = p1.profileId,
			.accountId = p1.accountId,
			.peerId = u"111"_q,
			.kind = u"search"_q,
			.normalizedQuery = u"deploy"_q,
			.offsetId = 50,
			.upperBoundId = 100,
			.issuedAtMs = nowMs,
		});

		check(!codec.decode(
			searchCursor, p2.profileId, p2.accountId, u"111"_q, u"search"_q, u"deploy"_q, nowMs).has_value(),
			"Cursor rejected for different profile");
		check(!codec.decode(
			searchCursor, p1.profileId, u"99999"_q, u"111"_q, u"search"_q, u"deploy"_q, nowMs).has_value(),
			"Cursor rejected for different account");
		check(!codec.decode(
			searchCursor, p1.profileId, p1.accountId, u"222"_q, u"search"_q, u"deploy"_q, nowMs).has_value(),
			"Cursor rejected for different chat");
		check(!codec.decode(
			searchCursor, p1.profileId, p1.accountId, u"111"_q, u"history"_q, u"deploy"_q, nowMs).has_value(),
			"Cursor rejected for different request kind");
		check(!codec.decode(
			searchCursor, p1.profileId, p1.accountId, u"111"_q, u"search"_q, u"other"_q, nowMs).has_value(),
			"Cursor rejected for different search query");

		auto tampered = searchCursor;
		tampered[0] = (tampered[0] == QLatin1Char('A')) ? QLatin1Char('B') : QLatin1Char('A');
		check(!codec.decode(
			tampered, p1.profileId, p1.accountId, u"111"_q, u"search"_q, u"deploy"_q, nowMs).has_value(),
			"Tampered cursor rejected");

		check(!codec.decode(
			searchCursor, p1.profileId, p1.accountId, u"111"_q, u"search"_q, u"deploy"_q,
			nowMs + CursorCodec::kCursorTtlMs + 1).has_value(),
			"Expired cursor (>24h) rejected");
	}

	// Test 6: Service, empty, forum topic_id, and related_chat_id serialization
	{
		CloudMessage svc = makeMsg(50, 500, QString(), true, false);
		svc.topicId = 12;
		CloudMessage emp = makeMsg(49, 490, QString(), false, true);
		CloudMessage doc = makeMsg(51, 510, u"report"_q);
		doc.hasMedia = true;
		doc.media = CloudMediaRef{
			.kind = u"document"_q,
			.downloadable = true,
			.fileName = u"report.pdf"_q,
			.mimeType = u"application/pdf"_q,
			.size = 1024,
		};

		const auto page = BuildCloudPage(
			{ doc, svc, emp },
			std::nullopt,
			p1,
			u"111"_q,
			u"history"_q,
			QString(),
			u"888"_q,
			codec,
			nowMs);
		check(page.has_value(), "Page with service/empty/media/related_chat_id built");
		if (page) {
			const auto j = page->toJson();
			check(j.value(u"related_chat_id"_q).toString() == u"888"_q,
				"related_chat_id preserved in response");
			const auto arr = j.value(u"messages"_q).toArray();
			check(arr.size() == 3, "All 3 messages serialized");
			check(arr[0].toObject().value(u"empty"_q).toBool() == true,
				"Empty message flag serialized");
			check(arr[1].toObject().value(u"service"_q).toBool() == true
				&& arr[1].toObject().value(u"topic_id"_q).toInteger() == 12,
				"Service flag and forum topic_id serialized");
			check(arr[2].toObject().value(u"media"_q).toObject().value(u"kind"_q).toString()
				== u"document"_q,
				"Media ref serialized");
		}
	}

	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}

	std::cout << "\nAll history tests passed!" << std::endl;
	return 0;
}
