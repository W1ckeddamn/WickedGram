/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/W1ckeddamn/WickedGram/blob/dev/LEGAL
*/
#include "agent_policy.h"

#include "agent_bridge/agent_settings.h"
#include "base/algorithm.h"

#include <algorithm>

namespace AgentBridge {

Policy::Policy() {
	loadFromSettings();
}

base::expected<Principal, PolicyError> Policy::resolvePrincipal(
		const QString &tokenHash) const {
	const auto it = _tokenHashToProfileIndex.find(tokenHash);
	if (it == _tokenHashToProfileIndex.end()) {
		return base::make_unexpected(PolicyError::InvalidToken);
	}
	
	const auto &profile = _profiles[it.value()];
	if (!profile.enabled) {
		return base::make_unexpected(PolicyError::ProfileDisabled);
	}
	
	// TODO: Check if account is actually active in current session
	// For now, we trust the accountId in the profile
	
	return Principal{
		.profileId = profile.id,
		.accountId = profile.accountId,
	};
}

bool Policy::authorize(
		const Principal &principal,
		uint64 peerId,
		ChatPermission permission) const {
	if (!principal.valid()) {
		return false;
	}
	
	// Find the profile
	const auto *profile = findProfile(principal.profileId);
	if (!profile || !profile->enabled) {
		return false;
	}
	
	// Account must match
	if (profile->accountId != principal.accountId) {
		return false;
	}
	
	// Find chat access
	const auto chatIt = std::find_if(
		profile->allowedChats.begin(),
		profile->allowedChats.end(),
		[peerId](const Profile::ChatAccess &access) {
			return access.peerId == peerId;
		});
	
	if (chatIt == profile->allowedChats.end()) {
		return false;  // Chat not in allowed list
	}
	
	// Check if permission is granted
	if (!chatIt->permissions.contains(permission)) {
		return false;
	}
	
	// Check dependencies
	switch (permission) {
	case ChatPermission::MessagesSearch:
	case ChatPermission::AttachmentsRead:
		// These require HistoryRead
		if (!chatIt->permissions.contains(ChatPermission::HistoryRead)) {
			return false;
		}
		break;
	case ChatPermission::FilesSend:
		// Requires MessagesSend
		if (!chatIt->permissions.contains(ChatPermission::MessagesSend)) {
			return false;
		}
		break;
	default:
		break;
	}
	
	return true;
}

void Policy::addProfile(Profile profile) {
	_profiles.push_back(std::move(profile));
	rebuildTokenIndex();
}

void Policy::updateProfile(const QString &profileId, Profile profile) {
	auto *existing = findProfile(profileId);
	if (existing) {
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

bool Policy::loadFromSettings() {
	// TODO: Load from AgentSettings with proper versioning
	// For now, return true for empty config
	_profiles.clear();
	rebuildTokenIndex();
	return true;
}

bool Policy::saveToSettings() const {
	// TODO: Save to AgentSettings with atomic write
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
