/*
This file is part of WickedGram Desktop,
the Telegram Desktop fork with enhanced features.

For license and copyright information please follow this link:
https://github.com/W1ckeddamn/WickedGram/blob/dev/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "base/expected.h"

#include <QtCore/QJsonObject>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <optional>
#include <vector>

namespace AgentBridge {

// Principal represents an authenticated API consumer
struct Principal {
	QString profileId;
	QString accountId;  // Decimal string of user ID
	
	[[nodiscard]] bool valid() const {
		return !profileId.isEmpty() && !accountId.isEmpty();
	}
	
	[[nodiscard]] bool operator==(const Principal &other) const {
		return profileId == other.profileId
			&& accountId == other.accountId;
	}
};

// ChatPermission defines what a profile can do in a chat
enum class ChatPermission {
	HistoryRead,      // List/metadata/text/previews/history
	MessagesSearch,   // Cloud search (requires HistoryRead)
	AttachmentsRead,  // Metadata and download (requires HistoryRead)
	MessagesSend,     // Send text/reply
	FilesSend,        // Send document/photo (requires MessagesSend)
	ChatsMarkRead,    // Change read marker
	PresenceTyping,   // Typing indicator
	UiOpen,           // Open chat in UI
};

[[nodiscard]] QString HashToken(const QString &token);
[[nodiscard]] QString GenerateToken();
[[nodiscard]] QString PermissionToString(ChatPermission permission);
[[nodiscard]] std::optional<ChatPermission> PermissionFromString(
	const QString &value);

// Profile configuration for a single connection
struct Profile {
	QString id;
	QString name;
	QString accountId;
	QString tokenHash;  // SHA-256 of token, not the token itself
	bool enabled = false;
	
	struct ChatAccess {
		uint64 peerId = 0;
		QSet<ChatPermission> permissions;
	};
	std::vector<ChatAccess> allowedChats;
	
	QStringList uploadRoots;  // For file sending
};

// Error codes for authorization failures
enum class PolicyError {
	InvalidToken,
	ProfileDisabled,
	AccountMismatch,
	AccountInactive,
	PermissionDenied,
	ChatNotFound,  // Also used for forbidden chats (no info leak)
};

[[nodiscard]] QString PolicyErrorCode(PolicyError error);

// Policy manages profiles and authorization decisions
class Policy final {
public:
	Policy();
	
	// Resolve bearer token to Principal
	[[nodiscard]] base::expected<Principal, PolicyError> resolvePrincipal(
		const QString &tokenHash) const;
	[[nodiscard]] base::expected<Principal, PolicyError> resolvePrincipal(
		const QString &tokenHash,
		const QString &activeAccountId) const;
	
	// Check if principal has an allowed entry for chat (used to avoid leaking unknown chats)
	[[nodiscard]] bool hasChatAccess(
		const Principal &principal,
		uint64 peerId) const;

	// Check if principal has permission for chat
	[[nodiscard]] bool authorize(
		const Principal &principal,
		uint64 peerId,
		ChatPermission permission) const;
	
	// Get all profiles (for settings UI)
	[[nodiscard]] const std::vector<Profile> &profiles() const {
		return _profiles;
	}
	[[nodiscard]] const Profile *profileById(const QString &profileId) const;
	
	// Profile management
	void addProfile(Profile profile);
	void updateProfile(const QString &profileId, Profile profile);
	void removeProfile(const QString &profileId);
	void rotateToken(const QString &profileId, const QString &newTokenHash);
	void clear();

	// JSON serialization
	[[nodiscard]] QJsonObject toJson() const;
	[[nodiscard]] bool fromJson(const QJsonObject &obj);
	
	// Configuration persistence
	[[nodiscard]] bool loadFromSettings();
	[[nodiscard]] bool saveToSettings() const;
	
private:
	std::vector<Profile> _profiles;
	QHash<QString, int> _tokenHashToProfileIndex;
	
	void rebuildTokenIndex();
	[[nodiscard]] const Profile *findProfile(const QString &profileId) const;
	[[nodiscard]] Profile *findProfile(const QString &profileId);
};

} // namespace AgentBridge
