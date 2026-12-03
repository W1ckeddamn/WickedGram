/*
This file is part of WickedGram Desktop,
an open-source fork of Telegram Desktop.
*/
#include "agent_bridge/agent_settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>

namespace Agent {
namespace {

constexpr auto kDefaultPort = uint16(40404);

QString &DefaultPathStorage() {
	static QString path;
	return path;
}

} // namespace

Settings::Settings(QString configPath)
: _configPath(std::move(configPath)) {
	if (_configPath.isEmpty()) {
		_configPath = ConfigPath();
	}
	load();
}

void Settings::SetDefaultConfigPath(const QString &path) {
	DefaultPathStorage() = path;
}

QString Settings::ConfigPath() {
	return DefaultPathStorage();
}

void Settings::setConfigPath(QString path) {
	_configPath = std::move(path);
	load();
	_updates.fire({});
}

void Settings::setEnabled(bool enabled) {
	if (_enabled != enabled) {
		_enabled = enabled;
		save();
		_updates.fire({});
	}
}

void Settings::setPort(uint16 port) {
	if (_port != port && port > 0) {
		_port = port;
		save();
		_updates.fire({});
	}
}

void Settings::setPolicy(AgentBridge::Policy policy) {
	_policy = std::move(policy);
	if (!_policy.profiles().empty()) {
		_legacyMigrationRequired = false;
	}
	save();
	_updates.fire({});
}

void Settings::addProfile(AgentBridge::Profile profile) {
	_policy.addProfile(std::move(profile));
	_legacyMigrationRequired = false;
	save();
	_updates.fire({});
}

void Settings::updateProfile(
		const QString &profileId,
		AgentBridge::Profile profile) {
	_policy.updateProfile(profileId, std::move(profile));
	save();
	_updates.fire({});
}

void Settings::removeProfile(const QString &profileId) {
	_policy.removeProfile(profileId);
	save();
	_updates.fire({});
}

void Settings::rotateProfileToken(
		const QString &profileId,
		const QString &newTokenHash) {
	_policy.rotateToken(profileId, newTokenHash);
	save();
	_updates.fire({});
}

void Settings::dismissLegacyMigration() {
	if (_legacyMigrationRequired) {
		_legacyMigrationRequired = false;
		save();
		_updates.fire({});
	}
}

void Settings::load() {
	_enabled = true;
	_port = kDefaultPort;
	_legacyMigrationRequired = false;
	_policy.clear();

	const auto path = _configPath.isEmpty() ? ConfigPath() : _configPath;
	if (path.isEmpty()) {
		return;
	}

	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}

	QJsonParseError parseError;
	const auto doc = QJsonDocument::fromJson(file.readAll(), &parseError);
	file.close();
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		return;
	}

	const auto obj = doc.object();
	if (obj.contains(u"enabled"_q)) {
		_enabled = obj.value(u"enabled"_q).toBool(true);
	}
	if (obj.contains(u"port"_q)) {
		const auto portVal = obj.value(u"port"_q).toInt(kDefaultPort);
		if (portVal > 0 && portVal <= 65535) {
			_port = static_cast<uint16>(portVal);
		}
	}

	const auto version = obj.value(u"version"_q).toInt(0);
	const auto hasLegacyToken = obj.contains(u"token"_q)
		&& !obj.value(u"token"_q).toString().trimmed().isEmpty();

	if (version >= kConfigVersion) {
		_legacyMigrationRequired = obj.value(
			u"legacy_migration_required"_q).toBool(false);
		_policy.fromJson(obj);
		// Ensure legacy plain token is never kept in v2 config.
		if (hasLegacyToken) {
			if (!_policy.profiles().empty()) {
				_legacyMigrationRequired = true;
			}
			save();
		}
	} else if (hasLegacyToken || version == 1) {
		// Migrate legacy single-token config without granting automatic access.
		_policy.clear();
		_legacyMigrationRequired = true;
		save();
	}
}

bool Settings::save() {
	const auto path = _configPath.isEmpty() ? ConfigPath() : _configPath;
	if (path.isEmpty()) {
		return false;
	}

	const auto info = QFileInfo(path);
	QDir().mkpath(info.absolutePath());

	auto obj = _policy.toJson();
	obj[u"version"_q] = kConfigVersion;
	obj[u"enabled"_q] = _enabled;
	obj[u"port"_q] = int(_port);
	obj[u"legacy_migration_required"_q] = _legacyMigrationRequired;

	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
	if (file.write(bytes) != bytes.size()) {
		file.cancelWriting();
		return false;
	}
	return file.commit();
}

bool Settings::ExportClientConfig(
		const QString &filePath,
		uint16 port,
		const QString &plainToken) {
	if (filePath.isEmpty() || port == 0 || plainToken.trimmed().isEmpty()) {
		return false;
	}
	const auto info = QFileInfo(filePath);
	QDir().mkpath(info.absolutePath());

	QJsonObject obj;
	obj[u"enabled"_q] = true;
	obj[u"port"_q] = int(port);
	obj[u"token"_q] = plainToken.trimmed();

	QSaveFile file(filePath);
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
	if (file.write(bytes) != bytes.size()) {
		file.cancelWriting();
		return false;
	}
	return file.commit();
}

bool Settings::IsValidUploadRoot(const QString &dirPath) {
	const auto trimmed = dirPath.trimmed();
	if (trimmed.isEmpty()) {
		return false;
	}
	const QFileInfo info(trimmed);
	if (!info.exists() || !info.isDir()) {
		return false;
	}
	const auto canonical = info.canonicalFilePath();
	if (canonical.isEmpty()) {
		return false;
	}
	if (QFileInfo(canonical).isRoot()) {
		return false;
	}
	const auto homeCanonical = QFileInfo(QDir::homePath()).canonicalFilePath();
	if (!homeCanonical.isEmpty() && canonical == homeCanonical) {
		return false;
	}
	return true;
}

Settings &GlobalSettings() {
	static Settings instance;
	return instance;
}

} // namespace Agent
