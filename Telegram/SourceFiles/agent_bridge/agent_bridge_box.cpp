/*
This file is part of WickedGram Desktop,
an open-source fork of Telegram Desktop.
*/
#include "agent_bridge/agent_bridge_box.h"

#include "agent_bridge/agent_bridge.h"
#include "agent_bridge/agent_policy.h"
#include "agent_bridge/agent_settings.h"
#include "base/flat_map.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/toast/toast.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_agent_bridge.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QRandomGenerator>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

namespace Agent {
namespace {

struct AccountEntry {
	QString accountId;
	QString label;
	Main::Session *session = nullptr;
};

struct PermissionEntry {
	AgentBridge::ChatPermission permission;
	tr::phrase<> label;
};

const std::vector<PermissionEntry> &AllPermissionEntries() {
	static const std::vector<PermissionEntry> entries = {
		{ AgentBridge::ChatPermission::HistoryRead, tr::lng_agent_bridge_perm_history_read },
		{ AgentBridge::ChatPermission::MessagesSearch, tr::lng_agent_bridge_perm_messages_search },
		{ AgentBridge::ChatPermission::AttachmentsRead, tr::lng_agent_bridge_perm_attachments_read },
		{ AgentBridge::ChatPermission::MessagesSend, tr::lng_agent_bridge_perm_messages_send },
		{ AgentBridge::ChatPermission::FilesSend, tr::lng_agent_bridge_perm_files_send },
		{ AgentBridge::ChatPermission::ChatsMarkRead, tr::lng_agent_bridge_perm_chats_mark_read },
		{ AgentBridge::ChatPermission::PresenceTyping, tr::lng_agent_bridge_perm_presence_typing },
		{ AgentBridge::ChatPermission::UiOpen, tr::lng_agent_bridge_perm_ui_open },
	};
	return entries;
}

QString GenerateProfileId() {
	auto id = u"prof_"_q;
	auto *rng = QRandomGenerator::system();
	for (auto i = 0; i < 2; ++i) {
		id += QString::number(rng->generate(), 16).rightJustified(8, '0');
	}
	return id;
}

std::vector<AccountEntry> CollectAuthorizedAccounts() {
	std::vector<AccountEntry> result;
	if (!Core::App().domain().started()) {
		return result;
	}
	for (const auto &account : Core::App().domain().orderedAccounts()) {
		const auto session = account->maybeSession();
		if (!session || !session->user()) {
			continue;
		}
		const auto id = QString::number(session->userId().bare);
		result.push_back({
			.accountId = id,
			.label = session->user()->name() + u" ("_q + id + u")"_q,
			.session = session,
		});
	}
	return result;
}

QString ResolveAccountLabel(const QString &accountId) {
	for (const auto &entry : CollectAuthorizedAccounts()) {
		if (entry.accountId == accountId) {
			return entry.label;
		}
	}
	return accountId;
}

QString ResolveChatTitle(const QString &accountId, uint64 peerId) {
	for (const auto &entry : CollectAuthorizedAccounts()) {
		if (entry.accountId == accountId && entry.session) {
			if (const auto peer = entry.session->data().peerLoaded(PeerId(peerId))) {
				return peer->name();
			}
		}
	}
	return u"Chat "_q + QString::number(peerId);
}

QString SummarizeChats(const AgentBridge::Profile &profile) {
	if (profile.allowedChats.empty()) {
		return QString();
	}
	QStringList parts;
	const auto count = std::min<int>(int(profile.allowedChats.size()), 3);
	for (auto i = 0; i < count; ++i) {
		const auto &access = profile.allowedChats[i];
		auto title = ResolveChatTitle(profile.accountId, access.peerId);
		QStringList caps;
		if (access.permissions.contains(AgentBridge::ChatPermission::HistoryRead)) {
			caps << u"read"_q;
		}
		if (access.permissions.contains(AgentBridge::ChatPermission::MessagesSearch)) {
			caps << u"search"_q;
		}
		if (access.permissions.contains(AgentBridge::ChatPermission::AttachmentsRead)) {
			caps << u"files"_q;
		}
		if (access.permissions.contains(AgentBridge::ChatPermission::MessagesSend)
			|| access.permissions.contains(AgentBridge::ChatPermission::FilesSend)) {
			caps << u"send"_q;
		}
		if (!caps.isEmpty()) {
			title += u" ("_q + caps.join(u"/"_q) + u")"_q;
		}
		parts << title;
	}
	if (int(profile.allowedChats.size()) > count) {
		parts << u"+"_q + QString::number(int(profile.allowedChats.size()) - count);
	}
	return parts.join(u"; "_q);
}

void TokenCreatedBox(
		not_null<Ui::GenericBox*> box,
		const QString &plainToken,
		uint16 port) {
	box->setTitle(tr::lng_agent_bridge_token_title());
	box->setWidth(st::boxWideWidth);

	box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_agent_bridge_token_once(),
			st::boxDividerLabel),
		st::agentSectionPadding);

	const auto tokenLabel = box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			plainToken,
			st::agentTokenLabel),
		st::agentSectionPadding);
	tokenLabel->setSelectable(true);

	const auto copyBtn = box->addRow(
		object_ptr<Ui::RoundButton>(
			box,
			tr::lng_agent_bridge_token_copy(),
			st::defaultBoxButton),
		st::agentSectionPadding);
	copyBtn->setClickedCallback([=] {
		QGuiApplication::clipboard()->setText(plainToken);
		Ui::Toast::Show(tr::lng_agent_bridge_token_copied(tr::now));
	});

	const auto exportBtn = box->addRow(
		object_ptr<Ui::RoundButton>(
			box,
			tr::lng_agent_bridge_token_export(),
			st::defaultBoxButton),
		st::agentSectionPadding);
	exportBtn->setClickedCallback([=] {
		FileDialog::GetWritePath(
			Core::App().getFileDialogParent(),
			tr::lng_agent_bridge_token_export(tr::now),
			u"Local Agent Config (*.local.json);;JSON (*.json)"_q,
			u"wickedgram_agent.local.json"_q,
			[=](QString &&result) {
				auto targetPath = result.trimmed();
				if (targetPath.isEmpty()) {
					return;
				}
				if (!targetPath.endsWith(u".local.json"_q, Qt::CaseInsensitive)
					&& !targetPath.endsWith(u".json"_q, Qt::CaseInsensitive)) {
					targetPath += u".local.json"_q;
				}
				if (Settings::ExportClientConfig(targetPath, port, plainToken)) {
					Ui::Toast::Show(tr::lng_agent_bridge_token_exported(tr::now));
				} else {
					Ui::Toast::Show(tr::lng_agent_bridge_token_export_failed(tr::now));
				}
			});
	});

	box->addButton(tr::lng_close(), [=] {
		box->closeBox();
	});
}

void PickChatBox(
		not_null<Ui::GenericBox*> box,
		not_null<Main::Session*> session,
		const std::vector<uint64> &existingPeerIds,
		Fn<void(uint64 peerId)> onPicked) {
	box->setTitle(tr::lng_agent_bridge_pick_chat_title());
	box->setWidth(st::boxWideWidth);

	auto added = 0;
	const auto list = session->data().chatsList();
	if (list && list->indexed()) {
		for (const auto &row : list->indexed()->all()) {
			const auto peer = row->key().peer();
			if (!peer) {
				continue;
			}
			const auto peerId = peer->id.value;
			if (std::find(existingPeerIds.begin(), existingPeerIds.end(), peerId)
				!= existingPeerIds.end()) {
				continue;
			}
			const auto btn = box->addRow(
				object_ptr<Ui::SettingsButton>(
					box,
					rpl::single(peer->name()),
					st::settingsButtonNoIcon),
				QMargins());
			btn->setClickedCallback([=] {
				onPicked(peerId);
				box->closeBox();
			});
			if (++added >= 150) {
				break;
			}
		}
	}

	if (added == 0) {
		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				tr::lng_agent_bridge_no_chats_available(),
				st::boxDividerLabel),
			st::agentSectionPadding);
	}

	box->addButton(tr::lng_cancel(), [=] {
		box->closeBox();
	});
}

void PortBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(tr::lng_agent_bridge_port_box_title());
	const auto portField = box->addRow(
		object_ptr<Ui::InputField>(
			box,
			st::agentPortInputField,
			Ui::InputField::Mode::SingleLine,
			tr::lng_agent_bridge_port_ph(),
			QString::number(GlobalSettings().port())),
		st::agentSectionPadding);

	box->addButton(tr::lng_box_ok(), [=] {
		bool ok = false;
		const auto val = portField->getLastText().trimmed().toInt(&ok);
		if (!ok || val < 1024 || val > 65535) {
			Ui::Toast::Show(tr::lng_agent_bridge_port_invalid(tr::now));
			return;
		}
		GlobalSettings().setPort(static_cast<uint16>(val));
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] {
		box->closeBox();
	});
}

void EditProfileBox(
		not_null<Ui::GenericBox*> box,
		std::optional<AgentBridge::Profile> existingProfile,
		Fn<void(AgentBridge::Profile profile, QString createdPlainToken)> onSaved) {
	const auto isCreate = !existingProfile.has_value();
	box->setTitle(isCreate
		? tr::lng_agent_bridge_edit_title_create()
		: tr::lng_agent_bridge_edit_title_configure());
	box->setWidth(st::boxWideWidth);

	auto state = std::make_shared<AgentBridge::Profile>(
		existingProfile.value_or(AgentBridge::Profile{
			.id = GenerateProfileId(),
			.enabled = true,
		}));

	const auto accounts = CollectAuthorizedAccounts();
	if (state->accountId.isEmpty() && !accounts.empty()) {
		state->accountId = accounts.front().accountId;
	}

	const auto nameField = box->addRow(
		object_ptr<Ui::InputField>(
			box,
			st::agentProfileNameField,
			Ui::InputField::Mode::SingleLine,
			tr::lng_agent_bridge_profile_name_ph(),
			state->name),
		st::agentSectionPadding);

	const auto accountLabel = box->lifetime().make_state<rpl::variable<QString>>(
		state->accountId.isEmpty()
			? tr::lng_agent_bridge_no_active_account(tr::now)
			: ResolveAccountLabel(state->accountId));

	const auto accountBtn = box->addRow(
		object_ptr<Ui::SettingsButton>(
			box,
			tr::lng_agent_bridge_bound_account(
				lt_account,
				accountLabel->value()),
			st::settingsButtonNoIcon),
		QMargins());

	accountBtn->setClickedCallback([=] {
		const auto currentAccounts = CollectAuthorizedAccounts();
		if (currentAccounts.empty()) {
			Ui::Toast::Show(tr::lng_agent_bridge_no_active_account(tr::now));
			return;
		}
		box->getDelegate()->show(Box([=](not_null<Ui::GenericBox*> choice) {
			QStringList labels;
			auto selected = 0;
			for (auto i = 0; i < int(currentAccounts.size()); ++i) {
				labels.push_back(currentAccounts[i].label);
				if (currentAccounts[i].accountId == state->accountId) {
					selected = i;
				}
			}
			SingleChoiceBox(choice, {
				.title = tr::lng_agent_bridge_pick_account_title(),
				.options = labels,
				.initialSelection = selected,
				.callback = [=](int index) {
					state->accountId = currentAccounts[index].accountId;
					*accountLabel = currentAccounts[index].label;
				},
			});
		}));
	});

	const auto layout = box->verticalLayout();
	Ui::AddSkip(layout);
	Ui::AddSubsectionTitle(layout, tr::lng_agent_bridge_allowed_chats());

	const auto chatsContainer = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		QMargins());

	const auto rebuildChats = std::make_shared<Fn<void()>>();
	*rebuildChats = [=] {
		chatsContainer->clear();
		for (auto idx = 0; idx < int(state->allowedChats.size()); ++idx) {
			const auto peerId = state->allowedChats[idx].peerId;
			const auto title = ResolveChatTitle(state->accountId, peerId);
			Ui::AddSubsectionTitle(chatsContainer, rpl::single(title));

			auto boxes = std::make_shared<base::flat_map<AgentBridge::ChatPermission, QPointer<Ui::Checkbox>>>();
			for (const auto &entry : AllPermissionEntries()) {
				const auto perm = entry.permission;
				const auto checked = state->allowedChats[idx].permissions.contains(perm);
				const auto cb = chatsContainer->add(
					object_ptr<Ui::Checkbox>(
						chatsContainer,
						entry.label(),
						checked),
					st::settingsCheckboxPadding);
				boxes->emplace(perm, cb);
				cb->checkedChanges(
				) | rpl::on_next([=](bool value) {
					if (idx >= int(state->allowedChats.size())) {
						return;
					}
					auto &perms = state->allowedChats[idx].permissions;
					if (value) {
						perms.insert(perm);
						if (perm == AgentBridge::ChatPermission::MessagesSearch
							|| perm == AgentBridge::ChatPermission::AttachmentsRead) {
							perms.insert(AgentBridge::ChatPermission::HistoryRead);
							if (const auto h = boxes->find(AgentBridge::ChatPermission::HistoryRead);
								h != boxes->end() && h->second && !h->second->checked()) {
								h->second->setChecked(true);
							}
						} else if (perm == AgentBridge::ChatPermission::FilesSend) {
							perms.insert(AgentBridge::ChatPermission::MessagesSend);
							if (const auto s = boxes->find(AgentBridge::ChatPermission::MessagesSend);
								s != boxes->end() && s->second && !s->second->checked()) {
								s->second->setChecked(true);
							}
						}
					} else {
						perms.remove(perm);
						if (perm == AgentBridge::ChatPermission::HistoryRead) {
							perms.remove(AgentBridge::ChatPermission::MessagesSearch);
							perms.remove(AgentBridge::ChatPermission::AttachmentsRead);
							for (const auto dep : {
								AgentBridge::ChatPermission::MessagesSearch,
								AgentBridge::ChatPermission::AttachmentsRead,
							}) {
								if (const auto d = boxes->find(dep);
									d != boxes->end() && d->second && d->second->checked()) {
									d->second->setChecked(false);
								}
							}
						} else if (perm == AgentBridge::ChatPermission::MessagesSend) {
							perms.remove(AgentBridge::ChatPermission::FilesSend);
							if (const auto d = boxes->find(AgentBridge::ChatPermission::FilesSend);
								d != boxes->end() && d->second && d->second->checked()) {
								d->second->setChecked(false);
							}
						}
					}
				}, cb->lifetime());
			}

			const auto removeChatBtn = chatsContainer->add(
				object_ptr<Ui::SettingsButton>(
					chatsContainer,
					tr::lng_agent_bridge_remove_chat(),
					st::settingsButtonNoIcon),
				QMargins());
			removeChatBtn->setClickedCallback([=] {
				crl::on_main(chatsContainer, [=] {
					if (idx < int(state->allowedChats.size())) {
						state->allowedChats.erase(state->allowedChats.begin() + idx);
						(*rebuildChats)();
					}
				});
			});
			Ui::AddDivider(chatsContainer);
		}
	};
	(*rebuildChats)();

	const auto chatsWeak = QPointer<Ui::VerticalLayout>(chatsContainer);
	const auto addChatBtn = box->addRow(
		object_ptr<Ui::SettingsButton>(
			box,
			tr::lng_agent_bridge_add_chat(),
			st::settingsButtonNoIcon),
		QMargins());
	addChatBtn->setClickedCallback([=] {
		Main::Session *targetSession = nullptr;
		for (const auto &entry : CollectAuthorizedAccounts()) {
			if (entry.accountId == state->accountId) {
				targetSession = entry.session;
				break;
			}
		}
		if (!targetSession) {
			targetSession = Core::App().activeAccount().maybeSession();
		}
		if (!targetSession) {
			Ui::Toast::Show(tr::lng_agent_bridge_no_active_account(tr::now));
			return;
		}
		std::vector<uint64> existing;
		existing.reserve(state->allowedChats.size());
		for (const auto &c : state->allowedChats) {
			existing.push_back(c.peerId);
		}
		box->getDelegate()->show(Box(
			PickChatBox,
			not_null<Main::Session*>(targetSession),
			existing,
			[=](uint64 peerId) {
				if (!chatsWeak) {
					return;
				}
				state->allowedChats.push_back({
					.peerId = peerId,
					.permissions = { AgentBridge::ChatPermission::HistoryRead },
				});
				(*rebuildChats)();
			}));
	});

	Ui::AddSkip(layout);
	Ui::AddSubsectionTitle(layout, tr::lng_agent_bridge_upload_roots());

	const auto rootsContainer = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		QMargins());

	const auto rebuildRoots = std::make_shared<Fn<void()>>();
	*rebuildRoots = [=] {
		rootsContainer->clear();
		for (auto idx = 0; idx < int(state->uploadRoots.size()); ++idx) {
			const auto rootPath = state->uploadRoots[idx];
			rootsContainer->add(
				object_ptr<Ui::FlatLabel>(
					rootsContainer,
					rootPath,
					st::agentMetaLabel),
				st::agentProfileMetaPadding);
			const auto removeRootBtn = rootsContainer->add(
				object_ptr<Ui::SettingsButton>(
					rootsContainer,
					tr::lng_agent_bridge_remove_upload_root(),
					st::settingsButtonNoIcon),
				QMargins());
			removeRootBtn->setClickedCallback([=] {
				crl::on_main(rootsContainer, [=] {
					if (idx < int(state->uploadRoots.size())) {
						state->uploadRoots.removeAt(idx);
						(*rebuildRoots)();
					}
				});
			});
		}
	};
	(*rebuildRoots)();

	const auto rootsWeak = QPointer<Ui::VerticalLayout>(rootsContainer);
	const auto addRootBtn = box->addRow(
		object_ptr<Ui::SettingsButton>(
			box,
			tr::lng_agent_bridge_add_upload_root(),
			st::settingsButtonNoIcon),
		QMargins());
	addRootBtn->setClickedCallback([=] {
		FileDialog::GetFolder(
			Core::App().getFileDialogParent(),
			tr::lng_agent_bridge_add_upload_root(tr::now),
			QString(),
			[=](QString &&result) {
				if (!rootsWeak) {
					return;
				}
				const auto dir = result.trimmed();
				if (dir.isEmpty()) {
					return;
				}
				if (!Settings::IsValidUploadRoot(dir)) {
					Ui::Toast::Show(tr::lng_agent_bridge_upload_root_unsafe(tr::now));
					return;
				}
				if (!state->uploadRoots.contains(dir)) {
					state->uploadRoots.push_back(dir);
					(*rebuildRoots)();
				}
			});
	});

	box->addButton(tr::lng_settings_save(), [=] {
		const auto trimmedName = nameField->getLastText().trimmed();
		if (trimmedName.isEmpty()) {
			Ui::Toast::Show(tr::lng_agent_bridge_profile_name_required(tr::now));
			return;
		}
		if (state->accountId.isEmpty()) {
			Ui::Toast::Show(tr::lng_agent_bridge_no_active_account(tr::now));
			return;
		}
		state->name = trimmedName;
		QString plainToken;
		if (isCreate || state->tokenHash.isEmpty()) {
			plainToken = AgentBridge::GenerateToken();
			state->tokenHash = AgentBridge::HashToken(plainToken);
		}
		onSaved(*state, plainToken);
		box->closeBox();
	});

	box->addButton(tr::lng_cancel(), [=] {
		box->closeBox();
	});
}

} // namespace

void BridgeBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(tr::lng_agent_bridge_title());
	box->setWidth(st::boxWideWidth);

	const auto enabledCheckbox = box->addRow(
		object_ptr<Ui::Checkbox>(
			box,
			tr::lng_agent_bridge_enable(),
			GlobalSettings().enabled()),
		st::settingsCheckboxPadding);

	enabledCheckbox->checkedChanges(
	) | rpl::on_next([=](bool checked) {
		GlobalSettings().setEnabled(checked);
	}, box->lifetime());

	const auto statusText = [=] {
		if (!GlobalSettings().enabled()) {
			return tr::lng_agent_bridge_status_disabled(tr::now);
		} else if (Bridge::Instance().isRunning()) {
			return tr::lng_agent_bridge_status_active(
				tr::now,
				lt_port,
				QString::number(Bridge::Instance().port()));
		} else {
			return tr::lng_agent_bridge_status_error(
				tr::now,
				lt_port,
				QString::number(GlobalSettings().port()));
		}
	};

	const auto statusLabel = box->addRow(
		object_ptr<Ui::FlatLabel>(
			box,
			statusText(),
			st::agentMetaLabel),
		st::agentProfileMetaPadding);

	const auto portText = box->lifetime().make_state<rpl::variable<QString>>(
		QString::number(GlobalSettings().port()));

	const auto portBtn = box->addRow(
		object_ptr<Ui::SettingsButton>(
			box,
			tr::lng_agent_bridge_port(
				lt_port,
				portText->value()),
			st::settingsButtonNoIcon),
		QMargins());
	portBtn->setClickedCallback([=] {
		box->getDelegate()->show(Box(PortBox));
	});

	const auto dynamicContainer = box->addRow(
		object_ptr<Ui::VerticalLayout>(box),
		QMargins());

	const auto rebuildContent = std::make_shared<Fn<void()>>();
	*rebuildContent = [=] {
		statusLabel->setText(statusText());
		*portText = QString::number(GlobalSettings().port());

		dynamicContainer->clear();

		if (GlobalSettings().legacyMigrationRequired()) {
			Ui::AddDivider(dynamicContainer);
			dynamicContainer->add(
				object_ptr<Ui::FlatLabel>(
					dynamicContainer,
					tr::lng_agent_bridge_migration_title(),
					st::agentMigrationTitle),
				st::agentProfileCardPadding);
			dynamicContainer->add(
				object_ptr<Ui::FlatLabel>(
					dynamicContainer,
					tr::lng_agent_bridge_migration_about(),
					st::boxDividerLabel),
				st::agentSectionPadding);
			const auto dismissBtn = dynamicContainer->add(
				object_ptr<Ui::SettingsButton>(
					dynamicContainer,
					tr::lng_agent_bridge_migration_dismiss(),
					st::settingsButtonNoIcon),
				QMargins());
			dismissBtn->setClickedCallback([=] {
				GlobalSettings().dismissLegacyMigration();
			});
		}

		Ui::AddDivider(dynamicContainer);
		Ui::AddSkip(dynamicContainer);
		Ui::AddSubsectionTitle(dynamicContainer, tr::lng_agent_bridge_profiles_title());

		const auto createBtn = dynamicContainer->add(
			object_ptr<Ui::SettingsButton>(
				dynamicContainer,
				tr::lng_agent_bridge_create_profile(),
				st::settingsButtonNoIcon),
			QMargins());
		createBtn->setClickedCallback([=] {
			box->getDelegate()->show(Box(
				EditProfileBox,
				std::optional<AgentBridge::Profile>(),
				[=](AgentBridge::Profile profile, QString createdPlainToken) {
					GlobalSettings().addProfile(std::move(profile));
					if (!createdPlainToken.isEmpty()) {
						box->getDelegate()->show(Box(
							TokenCreatedBox,
							createdPlainToken,
							GlobalSettings().port()));
					}
				}));
		});

		const auto &profiles = GlobalSettings().policy().profiles();
		if (profiles.empty()) {
			dynamicContainer->add(
				object_ptr<Ui::FlatLabel>(
					dynamicContainer,
					tr::lng_agent_bridge_no_profiles(),
					st::boxDividerLabel),
				st::agentSectionPadding);
			return;
		}

		for (const auto &profile : profiles) {
			Ui::AddDivider(dynamicContainer);
			dynamicContainer->add(
				object_ptr<Ui::FlatLabel>(
					dynamicContainer,
					profile.name,
					st::agentProfileTitle),
				st::agentProfileCardPadding);

			const auto statusStr = profile.enabled
				? tr::lng_agent_bridge_profile_enabled(tr::now)
				: tr::lng_agent_bridge_profile_disabled(tr::now);
			dynamicContainer->add(
				object_ptr<Ui::FlatLabel>(
					dynamicContainer,
					tr::lng_agent_bridge_profile_account(
						tr::now,
						lt_account,
						ResolveAccountLabel(profile.accountId),
						lt_status,
						statusStr),
					st::agentMetaLabel),
				st::agentProfileMetaPadding);

			const auto chatSummary = SummarizeChats(profile);
			dynamicContainer->add(
				object_ptr<Ui::FlatLabel>(
					dynamicContainer,
					chatSummary.isEmpty()
						? tr::lng_agent_bridge_profile_chats_none(tr::now)
						: tr::lng_agent_bridge_profile_chats_summary(
							tr::now,
							lt_summary,
							chatSummary),
					st::agentMetaLabel),
				st::agentProfileMetaPadding);

			dynamicContainer->add(
				object_ptr<Ui::FlatLabel>(
					dynamicContainer,
					profile.uploadRoots.isEmpty()
						? tr::lng_agent_bridge_profile_roots_none(tr::now)
						: tr::lng_agent_bridge_profile_roots_summary(
							tr::now,
							lt_folders,
							profile.uploadRoots.join(u", "_q)),
					st::agentMetaLabel),
				st::agentProfileMetaPadding);

			const auto profileCopy = profile;
			const auto configureBtn = dynamicContainer->add(
				object_ptr<Ui::SettingsButton>(
					dynamicContainer,
					tr::lng_agent_bridge_profile_configure(),
					st::settingsButtonNoIcon),
				QMargins());
			configureBtn->setClickedCallback([=] {
				box->getDelegate()->show(Box(
					EditProfileBox,
					std::optional<AgentBridge::Profile>(profileCopy),
					[=](AgentBridge::Profile updated, QString createdPlainToken) {
						GlobalSettings().updateProfile(profileCopy.id, std::move(updated));
						if (!createdPlainToken.isEmpty()) {
							box->getDelegate()->show(Box(
								TokenCreatedBox,
								createdPlainToken,
								GlobalSettings().port()));
						}
					}));
			});

			const auto rotateBtn = dynamicContainer->add(
				object_ptr<Ui::SettingsButton>(
					dynamicContainer,
					tr::lng_agent_bridge_profile_rotate(),
					st::settingsButtonNoIcon),
				QMargins());
			rotateBtn->setClickedCallback([=] {
				const auto newToken = AgentBridge::GenerateToken();
				GlobalSettings().rotateProfileToken(
					profileCopy.id,
					AgentBridge::HashToken(newToken));
				box->getDelegate()->show(Box(
					TokenCreatedBox,
					newToken,
					GlobalSettings().port()));
			});

			const auto toggleBtn = dynamicContainer->add(
				object_ptr<Ui::SettingsButton>(
					dynamicContainer,
					profileCopy.enabled
						? tr::lng_agent_bridge_profile_toggle_disable()
						: tr::lng_agent_bridge_profile_toggle_enable(),
					st::settingsButtonNoIcon),
				QMargins());
			toggleBtn->setClickedCallback([=] {
				auto updated = profileCopy;
				updated.enabled = !updated.enabled;
				GlobalSettings().updateProfile(profileCopy.id, std::move(updated));
			});

			const auto deleteBtn = dynamicContainer->add(
				object_ptr<Ui::SettingsButton>(
					dynamicContainer,
					tr::lng_agent_bridge_profile_delete(),
					st::settingsButtonNoIcon),
				QMargins());
			deleteBtn->setClickedCallback([=] {
				box->getDelegate()->show(Ui::MakeConfirmBox({
					.text = tr::lng_agent_bridge_profile_delete_confirm(
						lt_name,
						rpl::single(profileCopy.name)),
					.confirmed = [=](Fn<void()> close) {
						close();
						GlobalSettings().removeProfile(profileCopy.id);
					},
					.confirmText = tr::lng_agent_bridge_profile_delete(),
				}));
			});
		}
	};

	(*rebuildContent)();
	GlobalSettings().updates(
	) | rpl::on_next([=] {
		crl::on_main(box, [=] {
			(*rebuildContent)();
		});
	}, box->lifetime());

	box->addButton(tr::lng_close(), [=] {
		box->closeBox();
	});
}

} // namespace Agent
