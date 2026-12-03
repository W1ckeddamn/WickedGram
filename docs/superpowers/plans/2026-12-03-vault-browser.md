# Галерея медиахранилища — Implementation Plan

> Для исполнителя: executing-plans + test-driven-development. Самостоятельная поставка B; общий streamer policy подключается при наличии A.

**Goal:** Просматривать уже сохранённые vault-файлы и находить нужное без ручного разбора папки.

**Architecture:** Account-owned производный каталог получает события Vault save/rotate и восстанавливается worker-сканированием. Экран отображает страницы и ленивые previews; файловая папка остаётся источником истины.

**Tech Stack:** Qt/RPL, existing Vault/VaultCleanup, encrypted account storage, background workers.

**Spec:** [раздел B и общие условия](../specs/2026-12-03-client-improvements-design.md).

## Global Constraints

100 записей/страница; thumbnail cache 64 MiB; текущий аккаунт; legacy mtime — дата сохранения. Не менять существующую модель автосохранения, TTL/quota/protected chats. Нет автоматического удаления дубликатов. Новые metadata encrypted, сами vault-медиа остаются как сейчас.

## Review Focus

Legacy неизвестное имя; switch/logout во время worker; Rotate удалил открытый файл; symlink/junction; hardlinks и неверное обещание освобождённых байт.

## Файлы и interfaces

- Новые `data/data_vault_catalog.{h,cpp}`: `VaultEntry`, `VaultCatalog::query(filter, cursor)`, `rescan()`, `changes()`; ключ account/peer/message + managed path.
- Новый account-owned store `storage/storage_vault_catalog.{h,cpp}` с versioned encrypted records. Без независимого plaintext manifest.
- Новые `info/vault/info_vault_widget.{h,cpp}` и style: список/миниатюры, фильтры и действия.
- Новая фоновая служба `wicked/wicked_vault_duplicates.{h,cpp}`: группы по size/hash, refs сохраняются.
- Изменить wicked_vault save/Rotate только тонкими production событиями, wicked_settings_box entry, lang.strings, CMake и atlas.
- Tests: `tests/wicked_client/vault_catalog_tests.cpp`, `vault_duplicates_tests.cpp`; native overlay для UI.

## Этапы

- [ ] RED: каталог импортирует валидные legacy имена двух аккаунтов, не смешивает выборки, unknown не присваивает случайному peer; повторный scan не дублирует записи. Версионирование/повреждённый индекс → rebuild без удаления медиа.
- [ ] Реализовать metadata/store и cancellable worker scan; callbacks после account switch не применяются к новому экрану. New save регистрирует message_time при наличии, legacy не выдумывает его. Не инициировать загрузку из Telegram ради индекса.
- [ ] RED: фильтры типа/чата/периода/имени и сортировка сохраняют корректные страницы; исчезнувший файл не считается доступным; symlink/junction не обходятся при preview/delete.
- [ ] Реализовать экран/ленивые previews. Open source message использует account-bound штатную навигацию; если источник недоступен, объясняет это и сохраняет локальный файл. Document open только explicit action.
- [ ] RED: одинаковый размер с разными байтами не duplicate; одинаковые байты с разными refs образуют группу; mutation файла во время hash инвалидирует результат. Реализовать фоновое size→SHA-256 сравнение с cancellation, повторной проверкой identity/mtime/size.
- [ ] Добавить явный запуск поиска дублей и просмотр групп; перед любым подтверждённым delete повторная path/identity-проверка и byte compare для группы. Не добавлять массовое автоматическое удаление, не удалять source/cache/unknown.
- [ ] GREEN: native `--group vault-catalog`, `--group vault-duplicates`; UI с пустым каталогом/10 000 entries/удалением Rotate/сменой аккаунта, lazy thumbnail budget и streamer masking. Existing vault-cleanup tests остаются зелёными; их Python-аналоги не заменяют native проверку.
- [ ] Debug build, справка о plaintext media/hardlinks/legacy датах, review и отдельный коммит B.

## Готово, когда

Существующая папка открывается без миграции файлов, поиск/фильтры/навигация работают, UI не блокируется, unknown и данные других аккаунтов защищены. Дубликаты видны, но ничего не удаляется без явного действия пользователя.
