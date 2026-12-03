/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/W1ckeddamn/WickedGram/blob/dev/LEGAL
*/

#include "agent_bridge/agent_policy.h"
#include "agent_bridge/agent_settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <algorithm>
#include <iostream>
#include <vector>

using namespace AgentBridge;

namespace {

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
	profile.tokenHash = HashToken(token);
	profile.enabled = true;

	Profile::ChatAccess access;
	access.peerId = peerId;
	access.permissions = permissions;
	profile.allowedChats.push_back(access);

	return profile;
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

	// Test 1: Policy denies by default
	{
		Policy policy;

		Principal empty;
		check(!policy.authorize(empty, 123456, ChatPermission::HistoryRead),
			"Empty principal denied");

		auto result = policy.resolvePrincipal(HashToken(u"unknown"_q));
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

		policy.addProfile(makeTestProfile(
			u"p1"_q, accountId, token1, peerId1,
			{ChatPermission::HistoryRead}));
		policy.addProfile(makeTestProfile(
			u"p2"_q, accountId, token2, peerId2,
			{ChatPermission::HistoryRead}));

		auto principal1 = policy.resolvePrincipal(HashToken(token1), accountId);
		auto principal2 = policy.resolvePrincipal(HashToken(token2), accountId);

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

		policy.addProfile(makeTestProfile(
			u"ro"_q, u"123456789"_q, u"readonly"_q, 111,
			{ChatPermission::HistoryRead, ChatPermission::MessagesSearch}));

		auto principal = policy.resolvePrincipal(HashToken(u"readonly"_q));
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
		profile.tokenHash = HashToken(u"deptoken"_q);
		profile.enabled = true;

		Profile::ChatAccess access;
		access.peerId = 111;
		access.permissions = {ChatPermission::MessagesSearch}; // Missing HistoryRead
		profile.allowedChats.push_back(access);

		policy.addProfile(profile);

		auto principal = policy.resolvePrincipal(HashToken(u"deptoken"_q));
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

		auto result = policy.resolvePrincipal(HashToken(u"distoken"_q));
		check(!result.has_value() && result.error() == PolicyError::ProfileDisabled,
			"Disabled profile rejected");
	}

	// Test 6: Token rotation
	{
		Policy policy;

		policy.addProfile(makeTestProfile(
			u"rot"_q, u"123456789"_q, u"oldtoken"_q, 111,
			{ChatPermission::HistoryRead}));

		check(policy.resolvePrincipal(HashToken(u"oldtoken"_q)).has_value(),
			"Old token works");

		policy.rotateToken(u"rot"_q, HashToken(u"newtoken"_q));

		check(!policy.resolvePrincipal(HashToken(u"oldtoken"_q)).has_value(),
			"Old token revoked");
		check(policy.resolvePrincipal(HashToken(u"newtoken"_q)).has_value(),
			"New token works");
	}

	// Test 7: Account binding rejects inactive/mismatched active account
	{
		Policy policy;
		policy.addProfile(makeTestProfile(
			u"acc"_q, u"10001"_q, u"acctoken"_q, 501,
			{ChatPermission::HistoryRead}));

		const auto emptyAcc = policy.resolvePrincipal(
			HashToken(u"acctoken"_q), QString());
		check(!emptyAcc.has_value()
			&& emptyAcc.error() == PolicyError::AccountInactive,
			"Empty active account returns AccountInactive");

		const auto otherAcc = policy.resolvePrincipal(
			HashToken(u"acctoken"_q), u"10002"_q);
		check(!otherAcc.has_value()
			&& otherAcc.error() == PolicyError::AccountInactive,
			"Different active account returns AccountInactive");

		const auto matchAcc = policy.resolvePrincipal(
			HashToken(u"acctoken"_q), u"10001"_q);
		check(matchAcc.has_value(), "Matching active account resolves");
	}

	// Test 8: Filtering happens before limit
	{
		Policy policy;
		auto profile = makeTestProfile(
			u"flt"_q, u"10001"_q, u"flttoken"_q, 3,
			{ChatPermission::HistoryRead});
		profile.allowedChats.push_back({5, {ChatPermission::HistoryRead}});
		policy.addProfile(profile);

		const auto principal = policy.resolvePrincipal(
			HashToken(u"flttoken"_q), u"10001"_q);
		check(principal.has_value(), "Filter profile resolved");
		if (principal) {
			const std::vector<uint64> allChats = {1, 2, 3, 4, 5};
			std::vector<uint64> visible;
			const int limit = 2;
			for (const auto peerId : allChats) {
				if (!policy.authorize(*principal, peerId, ChatPermission::HistoryRead)) {
					continue;
				}
				visible.push_back(peerId);
				if (int(visible.size()) >= limit) {
					break;
				}
			}
			check(visible == std::vector<uint64>({3, 5}),
				"ACL filtering applied before limit");
		}
	}

	// Test 9: Versioned settings persistence without storing plaintext secret
	{
		QTemporaryDir dir;
		check(dir.isValid(), "Temp dir valid for settings test");
		const auto configPath = dir.path() + u"/wickedgram_agent.json"_q;
		const auto secret = u"wg_agent_supersecret_1234567890"_q;
		const auto rootDir = dir.path() + u"/uploads"_q;
		QDir().mkpath(rootDir);

		{
			Agent::Settings settings(configPath);
			settings.setPort(41414);
			auto profile = makeTestProfile(
				u"p_persist"_q, u"777"_q, secret, 999888777666ULL,
				{ChatPermission::HistoryRead, ChatPermission::MessagesSend});
			profile.uploadRoots.push_back(rootDir);
			settings.addProfile(std::move(profile));
		}

		QFile rawFile(configPath);
		check(rawFile.open(QIODevice::ReadOnly), "Saved config file opens");
		const auto rawBytes = rawFile.readAll();
		check(!rawBytes.contains(secret.toUtf8()),
			"Plaintext token is never written to server config");

		const auto doc = QJsonDocument::fromJson(rawBytes);
		check(doc.isObject()
			&& doc.object().value(u"version"_q).toInt() == Agent::Settings::kConfigVersion,
			"Config saved with version 2");

		Agent::Settings reloaded(configPath);
		check(reloaded.port() == 41414, "Reloaded port matches");
		check(!reloaded.legacyMigrationRequired(), "No legacy migration flag");
		const auto principal = reloaded.policy().resolvePrincipal(
			HashToken(secret), u"777"_q);
		check(principal.has_value(), "Reloaded profile resolves by token hash");
		if (principal) {
			check(reloaded.policy().authorize(
				*principal, 999888777666ULL, ChatPermission::MessagesSend),
				"Reloaded large peer ID permissions preserved");
		}
		check(reloaded.policy().profiles().size() == 1
			&& reloaded.policy().profiles()[0].uploadRoots == QStringList{rootDir},
			"Reloaded upload roots preserved");

		const auto exportPath = dir.path() + u"/assistant.local.json"_q;
		check(Agent::Settings::ExportClientConfig(exportPath, 41414, secret),
			"ExportClientConfig writes client config");
		QFile exportFile(exportPath);
		check(exportFile.open(QIODevice::ReadOnly), "Exported file opens");
		const auto exportObj = QJsonDocument::fromJson(exportFile.readAll()).object();
		check(exportObj.value(u"enabled"_q).toBool()
			&& exportObj.value(u"port"_q).toInt() == 41414
			&& exportObj.value(u"token"_q).toString() == secret,
			"Exported *.local.json contains enabled/port/token");
	}

	// Test 10: Legacy v1 config migration denies old token and clears plaintext
	{
		QTemporaryDir dir;
		check(dir.isValid(), "Temp dir valid for migration test");
		const auto configPath = dir.path() + u"/wickedgram_agent.json"_q;
		const auto legacySecret = u"wg_agent_legacy_token_123"_q;

		{
			QJsonObject legacyObj;
			legacyObj[u"enabled"_q] = true;
			legacyObj[u"port"_q] = 40505;
			legacyObj[u"token"_q] = legacySecret;
			QFile f(configPath);
			check(f.open(QIODevice::WriteOnly), "Write legacy fixture");
			f.write(QJsonDocument(legacyObj).toJson());
		}

		Agent::Settings migrated(configPath);
		check(migrated.legacyMigrationRequired(),
			"Legacy config triggers migration notice");
		check(migrated.port() == 40505, "Legacy port preserved");
		check(migrated.policy().profiles().empty(),
			"Legacy token does not auto-create profile");
		const auto resolved = migrated.policy().resolvePrincipal(
			HashToken(legacySecret));
		check(!resolved.has_value()
			&& resolved.error() == PolicyError::InvalidToken,
			"Legacy token has no access after migration");

		QFile migratedFile(configPath);
		check(migratedFile.open(QIODevice::ReadOnly), "Migrated config opens");
		const auto raw = migratedFile.readAll();
		check(!raw.contains(legacySecret.toUtf8()),
			"Legacy plaintext token scrubbed from disk");
	}

	// Test 11: Upload root validation rejects broad/unsafe roots
	{
		QTemporaryDir dir;
		check(dir.isValid(), "Temp dir valid for upload root test");
		const auto subDir = dir.path() + u"/safe_uploads"_q;
		QDir().mkpath(subDir);

		check(Agent::Settings::IsValidUploadRoot(subDir),
			"Subdirectory accepted as upload root");
		check(!Agent::Settings::IsValidUploadRoot(QDir::homePath()),
			"Home directory rejected as upload root");
		check(!Agent::Settings::IsValidUploadRoot(QDir::rootPath()),
			"Filesystem root rejected as upload root");
	}

	if (failures > 0) {
		std::cerr << "\n" << failures << " test(s) failed!" << std::endl;
		return 1;
	}

	std::cout << "\nAll policy tests passed!" << std::endl;
	return 0;
}
