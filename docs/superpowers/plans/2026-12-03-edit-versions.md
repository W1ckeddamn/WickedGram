# История версий сообщений — Implementation Plan

> Для исполнителя: executing-plans + test-driven-development. Самостоятельная поставка C.

**Goal:** Хранить наблюдавшиеся версии отдельно, показывать diff и сохранять чистое текущее тело сообщения.

**Architecture:** Session-owned store принимает clean server snapshots у входа обновлений; HistoryItem не склеивает старый текст с новым. Отдельный UI читает снимки и сравнивает выбранную соседнюю пару.

**Tech Stack:** Qt/RPL, current message/update pipeline, account encrypted storage, bounded Unicode diff.

**Spec:** [раздел C и общие условия](../specs/2026-12-03-client-improvements-design.md).

## Global Constraints

Opt-in SaveEditHistory; входящие обычный текст/подписи, без ephemeral/service/rich-page и без обещания восстановления пропущенных правок. 20 снимков/сообщение, 30 дней, 100 MiB/аккаунт; diff до 20 000 символов/версию, выше — безопасный side-by-side. Старый marker не парсить regex-миграцией.

## Review Focus

Baseline с прежней синтетической вставкой; repeated update; entities/emoji/RTL; copy/export/forward/MCP случайно включают прошлую редакцию; повреждённое хранилище и очистка.

## Файлы и interfaces

- Новые `data/data_message_versions.{h,cpp}`: `VersionSnapshot`, `MessageVersions::observeClean(fullId, textWithEntities, editTime, observedAt)`, `versions(fullId)`, `clear()`; сервис принадлежит сессии.
- Новый `storage/storage_message_versions.{h,cpp}`: encrypted versioned persistence/retention; атомарность и account namespace.
- Новый `history/view/history_view_version_diff.{h,cpp}`: bounded pure comparison по grapheme boundaries.
- Новые `boxes/message_versions_box.{h,cpp}` и .style, action в owning message-menu area.
- Изменить HistoryItem/update clean payload seam, убрать дописывание synthetic marker для новых updates; main/main_session service ownership, lang.strings, CMake, atlas.
- Tests: `tests/wicked_client/message_versions_tests.cpp`, `version_diff_tests.cpp`, native overlay для menu/copy/forward.

## Этапы

- [ ] RED: baseline + 3 разных edits → 4 снимка; duplicate payload не добавляет; одинаковый текст с изменёнными entities рассматривается как новая редакция, если меняется отображаемое форматирование. Disabled не собирает, запретные виды не попадают в store.
- [ ] Реализовать encrypted store/retention и clean payload capture. Для legacy polluted body не читать старую строку как baseline: первый свежий server payload начинает наблюдение. Capture идёт до декоративного отображения, server edit time отдельно от observed time.
- [ ] RED: после update current originalText/entities совпадают с server payload; copy-current/export/forward и agent ItemToJson не включают прошлую версию. Удалить append-логику для новых updates, не обрезать marker в старом тексте без server truth.
- [ ] RED: restart/dedup, trim 21→20, TTL/100 MiB eviction и corruption сохраняют текущую переписку; два аккаунта с совпадающими message IDs не смешиваются. Выполнить storage GREEN.
- [ ] RED: diff русских букв/emoji combining/RTL; добавление/удаление/замена/пустая подпись; oversize pair выбирает side-by-side без квадратичной обработки. Реализовать bounded diff без исполнения embedded markup.
- [ ] Добавить меню «История изменений», список observed timestamps, сравнение и explicit copy-version; состояния «нет наблюдавшихся версий» и «тип не поддерживается». Подключить streamer policy и очистку истории из настроек, отдельную от выключения capture.
- [ ] GREEN: native `--group message-versions`, `--group version-diff`; full update pipeline fixture и UI/copy/forward сценарий, после restart data остаются account-local. Debug build/review/отдельный коммит C.

## Готово, когда

История не меняет текущее сообщение и не утягивается в обычные действия, UI честно говорит о локально наблюдавшихся версиях, лимиты и миграционная граница проверены.
