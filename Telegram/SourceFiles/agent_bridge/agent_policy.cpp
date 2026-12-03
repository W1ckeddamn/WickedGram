/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/W1ckeddamn/WickedGram/blob/dev/LEGAL
*/
#include "agent_bridge/agent_policy.h"

#include "agent_bridge/agent_settings.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonArray>
#include <QtCore/QRandomGenerator>
#include <algorithm>

namespace AgentBridge {
namespace {

constexpr auto kAllPermissions = {
	ChatPermission::HistoryRead,
	ChatPermission::MessagesSearch,
	ChatPermission::AttachmentsRead,
	ChatPermission::MessagesSend,
	ChatPermission::FilesSend,
	ChatPermission::ChatsMarkRead,
	ChatPermission::PresenceTyping,
	ChatPermission::UiOpen,
};

} // namespace

QString HashToken(const QString &token) {
	const auto trimmed = token.trimmed();
	if (trimmed.isEmpty()) {
		return QString();
	}
	return QString::fromLatin1(
		QCryptographicHash::hash(
			trimmed.toUtf8(),
			QCryptographicHash::Sha256).toHex());
}

QString GenerateToken() {
	auto token = u"wg_agent_"_q;
	auto *rng = QRandomGenerator::system();
	for (auto i = 0; i < 4; ++i) {
		const auto val = rng->generate();
		token += QString::number(val, 16).rightJustified(8, '0');
	}
	return token;
}

QString PermissionToString(ChatPermission permission) {
	switch (permission) {
	case ChatPermission::HistoryRead: return u"history.read"_q;
	case ChatPermission::MessagesSearch: return u"messages.search"_q;
	case ChatPermission::AttachmentsRead: return u"attachments.read"_q;
	case ChatPermission::MessagesSend: return u"messages.send"_q;
	case ChatPermission::FilesSend: return u"files.send"_q;
	case ChatPermission::ChatsMarkRead: return u"chats.mark_read"_q;
	case ChatPermission::PresenceTyping: return u"presence.typing"_q;
	case ChatPermission::UiOpen: return u"ui.open"_q;
	}
	return QString();
}

std::optional<ChatPermission> PermissionFromString(const QString &value) {
	for (const auto perm : kAllPermissions) {
		if (PermissionToString(perm) == value) {
			return perm;
		}
	}
	return std::nullopt;
}

QString PolicyErrorCode(PolicyError error) {
	switch (error) {
	case PolicyError::InvalidToken: return u"invalid_token"_q;
	case PolicyError::ProfileDisabled: return u"profile_disabled"_q;
	case PolicyError::AccountMismatch: return u"account_mismatch"_q;
	case PolicyError::AccountInactive: return u"account_inactive"_q;
	case PolicyError::PermissionDenied: return u"permission_denied"_q;
	case PolicyError::ChatNotFound: return u"not_found"_q;
	}
	return u"unknown"_q;
}

Policy::Policy() = default;

base::expected<Principal, PolicyError> Policy::resolvePrincipal(
		const QString &tokenHash) const {
	if (tokenHash.isEmpty()) {
		return base::make_unexpected(PolicyError::InvalidToken);
	}
	const auto it = _tokenHashToProfileIndex.find(tokenHash);
	if (it == _tokenHashToProfileIndex.end()) {
		return base::make_unexpected(PolicyError::InvalidToken);
	}

	const auto &profile = _profiles[it.value()];
	if (!profile.enabled) {
		return base::make_unexpected(PolicyError::ProfileDisabled);
	}
	if (profile.id.isEmpty() || profile.accountId.isEmpty()) {
		return base::make_unexpected(PolicyError::AccountInactive);
	}

	return Principal{
		.profileId = profile.id,
		.accountId = profile.accountId,
	};
}

base::expected<Principal, PolicyError> Policy::resolvePrincipal(
		const QString &tokenHash,
		const QString &activeAccountId) const {
	auto resolved = resolvePrincipal(tokenHash);
	if (!resolved) {
		return resolved;
	}
	if (activeAccountId.isEmpty() || resolved->accountId != activeAccountId) {
		return base::make_unexpected(PolicyError::AccountInactive);
	}
	return resolved;
}

bool Policy::hasChatAccess(
		const Principal &principal,
		uint64 peerId) const {
	if (!principal.valid() || peerId == 0) {
		return false;
	}
	const auto *profile = findProfile(principal.profileId);
	if (!profile || !profile->enabled) {
		return false;
	}
	if (profile->accountId != principal.accountId) {
		return false;
	}
	const auto chatIt = std::find_if(
		profile->allowedChats.begin(),
		profile->allowedChats.end(),
		[peerId](const Profile::ChatAccess &access) {
			return access.peerId == peerId;
		});
	return (chatIt != profile->allowedChats.end())
		&& !chatIt->permissions.isEmpty();
}

bool Policy::authorize(
		const Principal &principal,
		uint64 peerId,
		ChatPermission permission) const {
	if (!principal.valid() || peerId == 0) {
		return false;
	}

	const auto *profile = findProfile(principal.profileId);
	if (!profile || !profile->enabled) {
		return false;
	}

	if (profile->accountId != principal.accountId) {
		return false;
	}

	const auto chatIt = std::find_if(
		profile->allowedChats.begin(),
		profile->allowedChats.end(),
		[peerId](const Profile::ChatAccess &access) {
			return access.peerId == peerId;
		});

	if (chatIt == profile->allowedChats.end()) {
		return false;
	}

	if (!chatIt->permissions.contains(permission)) {
		return false;
	}

	switch (permission) {
	case ChatPermission::MessagesSearch:
	case ChatPermission::AttachmentsRead:
		if (!chatIt->permissions.contains(ChatPermission::HistoryRead)) {
			return false;
		}
		break;
	case ChatPermission::FilesSend:
		if (!chatIt->permissions.contains(ChatPermission::MessagesSend)) {
			return false;
		}
		break;
	default:
		break;
	}

	return true;
}

const Profile *Policy::profileById(const QString &profileId) const {
	return findProfile(profileId);
}

void Policy::addProfile(Profile profile) {
	_profiles.push_back(std::move(profile));
	rebuildTokenIndex();
}

void Policy::updateProfile(const QString &profileId, Profile profile) {
	if (auto *existing = findProfile(profileId)) {
		*existing = std::move(profile);
		rebuildTokenIndex();
	}
}

void Policy::removeProfile(const QString &profileId) {
	_profiles.erase(
		std::remove_if(
			_profiles.begin(),
			_profiles.end(),
			[&](const Profile &p) { return p.id == profileId; }),
		_profiles.end());
	rebuildTokenIndex();
}

void Policy::rotateToken(
		const QString &profileId,
		const QString &newTokenHash) {
	if (auto *profile = findProfile(profileId)) {
		profile->tokenHash = newTokenHash;
		rebuildTokenIndex();
	}
}

void Policy::clear() {
	_profiles.clear();
	_tokenHashToProfileIndex.clear();
}

QJsonObject Policy::toJson() const {
	QJsonArray profilesArray;
	for (const auto &profile : _profiles) {
		QJsonObject pObj;
		pObj[u"id"_q] = profile.id;
		pObj[u"name"_q] = profile.name;
		pObj[u"account_id"_q] = profile.accountId;
		pObj[u"token_hash"_q] = profile.tokenHash;
		pObj[u"enabled"_q] = profile.enabled;

		QJsonArray chatsArray;
		for (const auto &chat : profile.allowedChats) {
			QJsonObject cObj;
			cObj[u"peer_id"_q] = QString::number(chat.peerId);
			QJsonArray permsArray;
			for (const auto perm : kAllPermissions) {
				if (chat.permissions.contains(perm)) {
					permsArray.append(PermissionToString(perm));
				}
			}
			cObj[u"permissions"_q] = permsArray;
			chatsArray.append(cObj);
		}
		pObj[u"allowed_chats"_q] = chatsArray;

		QJsonArray rootsArray;
		for (const auto &root : profile.uploadRoots) {
			rootsArray.append(root);
		}
		pObj[u"upload_roots"_q] = rootsArray;

		profilesArray.append(pObj);
	}
	QJsonObject root;
	root[u"profiles"_q] = profilesArray;
	return root;
}

bool Policy::fromJson(const QJsonObject &obj) {
	std::vector<Profile> loaded;
	const auto profilesVal = obj.value(u"profiles"_q);
	if (!profilesVal.isArray()) {
		return false;
	}
	const auto profilesArray = profilesVal.toArray();
	for (const auto &item : profilesArray) {
		if (!item.isObject()) {
			continue;
		}
		const auto pObj = item.toObject();
		Profile profile;
		profile.id = pObj.value(u"id"_q).toString().trimmed();
		profile.name = pObj.value(u"name"_q).toString().trimmed();
		profile.accountId = pObj.value(u"account_id"_q).toString().trimmed();
		profile.tokenHash = pObj.value(u"token_hash"_q).toString().trimmed();
		profile.enabled = pObj.value(u"enabled"_q).toBool(false);
		if (profile.id.isEmpty() || profile.accountId.isEmpty()) {
			continue;
		}

		const auto chatsVal = pObj.value(u"allowed_chats"_q);
		if (chatsVal.isArray()) {
			for (const auto &chatItem : chatsVal.toArray()) {
				if (!chatItem.isObject()) {
					continue;
				}
				const auto cObj = chatItem.toObject();
				const auto peerVal = cObj.value(u"peer_id"_q);
				uint64 peerId = 0;
				bool ok = false;
				if (peerVal.isString()) {
					peerId = peerVal.toString().trimmed().toULongLong(&ok);
				} else if (peerVal.isDouble()) {
					const auto num = peerVal.toInteger(-1);
					if (num > 0) {
						peerId = static_cast<uint64>(num);
						ok = true;
					}
				}
				if (!ok || peerId == 0) {
					continue;
				}
				Profile::ChatAccess access;
				access.peerId = peerId;
				const auto permsVal = cObj.value(u"permissions"_q);
				if (permsVal.isArray()) {
					for (const auto &permItem : permsVal.toArray()) {
						if (const auto perm = PermissionFromString(permItem.toString())) {
							access.permissions.insert(*perm);
						}
					}
				}
				profile.allowedChats.push_back(std::move(access));
			}
		}

		const auto rootsVal = pObj.value(u"upload_roots"_q);
		if (rootsVal.isArray()) {
			for (const auto &rootItem : rootsVal.toArray()) {
				const auto rootStr = rootItem.toString().trimmed();
				if (!rootStr.isEmpty()) {
					profile.uploadRoots.push_back(rootStr);
				}
			}
		}

		loaded.push_back(std::move(profile));
	}

	_profiles = std::move(loaded);
	rebuildTokenIndex();
	return true;
}

bool Policy::loadFromSettings() {
	*this = Agent::GlobalSettings().policy();
	return true;
}

bool Policy::saveToSettings() const {
	Agent::GlobalSettings().setPolicy(*this);
	return true;
}

void Policy::rebuildTokenIndex() {
	_tokenHashToProfileIndex.clear();
	for (auto i = 0; i < int(_profiles.size()); ++i) {
		const auto &profile = _profiles[i];
		if (!profile.tokenHash.isEmpty()) {
			_tokenHashToProfileIndex[profile.tokenHash] = i;
		}
	}
}

const Profile *Policy::findProfile(const QString &profileId) const {
	const auto it = std::find_if(
		_profiles.begin(),
		_profiles.end(),
		[&](const Profile &p) { return p.id == profileId; });
	return (it != _profiles.end()) ? &*it : nullptr;
}

Profile *Policy::findProfile(const QString &profileId) {
	const auto it = std::find_if(
		_profiles.begin(),
		_profiles.end(),
		[&](const Profile &p) { return p.id == profileId; });
	return (it != _profiles.end()) ? &*it : nullptr;
}

} // namespace AgentBridge
