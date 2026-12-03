# Режим стримера — Implementation Plan

> Для исполнителя: executing-plans + test-driven-development. Реализация не начата; это самостоятельная поставка A.

**Goal:** Закрыть подтверждённые пробелы маскировки открытого чата, профиля и поиска, включая дополнительные окна.

**Architecture:** Один presentation policy по existing StreamerMode; чувствительные widgets заменяются непрозрачной заглушкой, custom-painted элементы применяют тот же policy. Данные и исходный текст не изменяются.

**Tech Stack:** существующие Qt widgets/RPL/style/localization и native testagent.

**Spec:** [раздел A и общие условия](../specs/2026-12-03-client-improvements-design.md).

## Global Constraints

Полный список поверхностей/исключений в spec обязателен. Новые категории включены по умолчанию, действуют только при общем режиме. Без hover-reveal, blur и изменения Telegram read-state/draft. Не обещать управление внешними кешами ОС.

## Review Focus

Первый кадр нового окна; отдельное окно/аккаунт; tooltip и accessibility; скрытый, но доступный фокусу composer; восстановление позиции/черновика при отключении.

## Файлы и interfaces

- Новые `Telegram/SourceFiles/wicked/wicked_streamer_policy.{h,cpp}`: category→mask decision, reactive updates; без владения экранами.
- Новый reusable widget `Telegram/SourceFiles/ui/widgets/privacy_shield.{h,cpp}` и style: `PrivacyShield::setMasked(bool)`, управляет видимостью/focus исходной области.
- Изменить wicked_config и wicked_settings_box; lang.strings; Telegram/CMakeLists.txt и SourceFiles/AGENTS.md.
- Подключения в owning areas: window/section_widget, history/compose/header, info/info_wrap_widget, dialogs search painting, media/view. Точные entry points определить инвентаризацией; не заводить параллельный chat renderer в wicked/.
- Tests: новые `tests/wicked_client/streamer_policy_tests.cpp` и native overlay с матрицей окон.

## Этапы

- [ ] Инвентаризировать все поверхности из spec и записать точный widget/paint owner и правило для каждой в тестовом manifest. Проверить реальные nearest AGENTS, а не только общую карту.
- [ ] RED: policy table — off не маскирует, on + category маскирует; изменение reactive-флага обновляет все подписанные окна. Widget test: после setMasked скрытый child отсутствует в focus chain/AX, не копируется скрытый текст; новая sensitive surface создаётся закрытой.
- [ ] Реализовать policy и shield; сохранять исходные visibility/focus/scroll состояния, lifetime subscriptions принадлежат владельцу окна. Не навешивать маску только поверх продолжающего получать ввод widget.
- [ ] Подключить chat/profile/search, затем отдельные chat/media windows, window titles, меню/tooltip/preview. Перепроверить текущую notifications masking, не создавать второй механизм.
- [ ] GREEN: native `--group streamer`; сценарий screenshot + accessibility проверяет контрольный секрет на всех поверхностях, включая frame immediately after opening. Смена аккаунта, resize/theme/scale и toggle не раскрывают секрет и не портят draft/read-state.
- [ ] Обновить описание настроек по фактическому покрытию. Сохранить известные платформенные ограничения без обещания стирания чужих screenshot caches. Debug build/review/отдельный коммит A.

## Готово, когда

Нет непокрытого entry point из manifest; native tests и визуальная проверка пройдены; маска выключается без потери работы. Новые окна B/C/D обязаны использовать этот policy при своём создании.
