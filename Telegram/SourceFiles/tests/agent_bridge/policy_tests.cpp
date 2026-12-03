/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/W1ckeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_policy.h"

#include <QCryptographicHash>
#include <iostream>

using namespace AgentBridge;

namespace {

QString hashToken(const QString &token) {
	return QString::fromUtf8(
		QCryptographicHash::hash(
			token.toUtf8(),
			QCryptographicHash::Sha256).toHex());
}

Profile makeTestProfile(
		const QString &id,
		const QString &accountId,
		const QString &token,
		uint64 peerId,
		QSet<ChatPermission> permissions) {
	Profile profile;
	profile.id = id;
	profile.name = "Test Profile " + id;
	profile.accountId = accountId;
	profile.tokenHash = hashToken(token);
	profile.enabled = true;
	
	Profile::ChatAccess access;
	access.peerId = peerId;
	access.permissions = permissions;
	profile.allowedChats.push_back(access);
	
	return profile;
}

} // namespace

int main() {
	auto failures = 0;
	const auto check = [&](bool ok, const char *name) {
		if (!ok) {
			std::cerr << "FAIL: " << name << std::endl;
			++failures;
		} else {
			std::cout << "PASS: " << name << std::endl;
		}
	};
	
	// Test 1: Policy denies by default
	{
		Policy policy;
		
		Principal empty;
		check(!policy.authorize(empty, 123456, ChatPermission::HistoryRead),
			"Empty principal denied");
		
		auto result = policy.resolvePrincipal(hashToken(u"unknown"_q));
		check(!result.has_value() && result.error() == PolicyError::InvalidToken,
			"Unknown token rejected");
	}
	
	// Test 2: Different profiles are isolated
	{
		Policy policy;
		
		const auto token1 = u"token1"_q;
		const auto token2 = u"token2"_q;
		const auto accountId = u"123456789"_q;
		const auto peerId1 = uint64(111);
		const auto peerId2 = uint64(222);
		
		auto profile1 = makeTestProfile(
			u"p1"_q, accountId, token1, peerId1,
			{ChatPermission::HistoryRead});
		policy.addProfile(profile1);
		
		auto profile2 = makeTestProfile(
			u"p2"_q, accountId, token2, peerId2,
			{ChatPermission::HistoryRead});
		policy.addProfile(profile2);
		
		auto principal1 = policy.resolvePrincipal(hashToken(token1));
		auto principal2 = policy.resolvePrincipal(hashToken(token2));
		
		check(principal1.has_value(), "Profile 1 resolved");
		check(principal2.has_value(), "Profile 2 resolved");
		
		if (principal1 && principal2) {
			check(policy.authorize(*principal1, peerId1, ChatPermission::HistoryRead),
				"Profile 1 accesses own chat");
			check(!policy.authorize(*principal1, peerId2, ChatPermission::HistoryRead),
				"Profile 1 denied other chat");
			check(policy.authorize(*principal2, peerId2, ChatPermission::HistoryRead),
				"Profile 2 accesses own chat");
			check(!policy.authorize(*principal2, peerId1, ChatPermission::HistoryRead),
				"Profile 2 denied other chat");
		}
	}
	
	// Test 3: Read permission without send
	{
		Policy policy;
		
		auto profile = makeTestProfile(
			u"ro"_q, u"123456789"_q, u"readonly"_q, 111,
			{ChatPermission::HistoryRead, ChatPermission::MessagesSearch});
		policy.addProfile(profile);
		
		auto principal = policy.resolvePrincipal(hashToken(u"readonly"_q));
		check(principal.has_value(), "Readonly profile resolved");
		
		if (principal) {
			check(policy.authorize(*principal, 111, ChatPermission::HistoryRead),
				"Read allowed");
			check(policy.authorize(*principal, 111, ChatPermission::MessagesSearch),
				"Search allowed");
			check(!policy.authorize(*principal, 111, ChatPermission::MessagesSend),
				"Send denied");
			check(!policy.authorize(*principal, 111, ChatPermission::FilesSend),
				"File send denied");
		}
	}
	
	// Test 4: Permission dependencies
	{
		Policy policy;
		
		Profile profile;
		profile.id = u"dep"_q;
		profile.accountId = u"123456789"_q;
		profile.tokenHash = hashToken(u"deptoken"_q);
		profile.enabled = true;
		
		Profile::ChatAccess access;
		access.peerId = 111;
		access.permissions = {ChatPermission::MessagesSearch}; // Missing HistoryRead
		profile.allowedChats.push_back(access);
		
		policy.addProfile(profile);
		
		auto principal = policy.resolvePrincipal(hashToken(u"deptoken"_q));
		check(principal.has_value(), "Dependency test profile resolved");
		
		if (principal) {
			check(!policy.authorize(*principal, 111, ChatPermission::MessagesSearch),
				"Search denied without HistoryRead");
		}
	}
	
	// Test 5: Disabled profile
	{
		Policy policy;
		
		auto profile = makeTestProfile(
			u"dis"_q, u"123456789"_q, u"distoken"_q, 111,
			{ChatPermission::HistoryRead});
		profile.enabled = false;
		policy.addProfile(profile);
		
		auto result = policy.resolvePrincipal(hashToken(u"distoken"_q));
		check(!result.has_value() && result.error() == PolicyError::ProfileDisabled,
			"Disabled profile rejected");
	}
	
	// Test 6: Token rotation
	{
		Policy policy;
		
		auto profile = makeTestProfile(
			u"rot"_q, u"123456789"_q, u"oldtoken"_q, 111,
			{ChatPermission::HistoryRead});
		policy.addProfile(profile);
		
		check(policy.resolvePrincipal(hashToken(u"oldtoken"_q)).has_value(),
			"Old token works");
		
		policy.rotateToken(u"rot"_q, hashToken(u"newtoken"_q));
		
		check(!policy.resolvePrincipal(hashToken(u"oldtoken"_q)).has_value(),
			"Old token revoked");
		check(policy.resolvePrincipal(hashToken(u"newtoken"_q)).has_value(),
			"New token works");
	}
	
	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}
	
	std::cout << "\nAll policy tests passed!" << std::endl;
	return 0;
}
