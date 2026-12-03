/*
This file is part of WickedGram Desktop,
an open-source fork of Telegram Desktop.
*/
#pragma once

#include "agent_bridge/agent_policy.h"
#include "base/basic_types.h"

#include <QtCore/QString>
#include <rpl/event_stream.h>
#include <rpl/producer.h>

namespace Agent {

class Settings final {
public:
	static constexpr int kConfigVersion = 2;

	explicit Settings(QString configPath = {});

	[[nodiscard]] bool enabled() const {
		return _enabled;
	}
	[[nodiscard]] uint16 port() const {
		return _port;
	}
	[[nodiscard]] bool legacyMigrationRequired() const {
		return _legacyMigrationRequired;
	}
	[[nodiscard]] const AgentBridge::Policy &policy() const {
		return _policy;
	}
	[[nodiscard]] const QString &configPath() const {
		return _configPath;
	}

	void setEnabled(bool enabled);
	void setPort(uint16 port);
	void setPolicy(AgentBridge::Policy policy);
	void addProfile(AgentBridge::Profile profile);
	void updateProfile(
		const QString &profileId,
		AgentBridge::Profile profile);
	void removeProfile(const QString &profileId);
	void rotateProfileToken(
		const QString &profileId,
		const QString &newTokenHash);
	void dismissLegacyMigration();

	void setConfigPath(QString path);
	void load();
	[[nodiscard]] bool save();

	[[nodiscard]] rpl::producer<> updates() const {
		return _updates.events();
	}

	static void SetDefaultConfigPath(const QString &path);
	[[nodiscard]] static QString ConfigPath();
	[[nodiscard]] static bool ExportClientConfig(
		const QString &filePath,
		uint16 port,
		const QString &plainToken);
	[[nodiscard]] static bool IsValidUploadRoot(const QString &dirPath);

private:
	QString _configPath;
	bool _enabled = true;
	uint16 _port = 40404;
	bool _legacyMigrationRequired = false;
	AgentBridge::Policy _policy;

	rpl::event_stream<> _updates;
};

[[nodiscard]] Settings &GlobalSettings();

} // namespace Agent
