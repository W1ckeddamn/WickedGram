# «Ответить позже» — Implementation Plan

> Для исполнителя: executing-plans + test-driven-development. Самостоятельная поставка D; это план функции внутри клиента, не создание автоматизации Codex.

**Goal:** Локальная очередь сообщений с дедлайном, заметкой, переносом и выполнением.

**Architecture:** Session-owned service хранит account-bound refs и due state. Единый scheduler пересчитывает сроки при startup/resume/clock changes и использует штатные уведомления. Server reminders в Избранном не изменяются.

**Tech Stack:** Qt/RPL/QTimeZone, account encrypted storage, existing notifications/navigation.

**Spec:** [раздел D и общие условия](../specs/2026-12-03-client-improvements-design.md).

## Global Constraints

Локальная функция без cross-device sync и уведомлений после полного выхода. До 5000 записей/аккаунт, note до 1000 символов; done retention 30 дней, pending не очищать по возрасту. «Готово» не отправляет сообщение и не меняет read-state. Сроки UTC, правила timezone/DST из spec.

## Review Focus

Переход DST; sleep/restart и дубли уведомлений; смена аккаунта/lock; удалённый исходник; повторное добавление одного pending message.

## Файлы и interfaces

- Новые `data/data_reply_later.{h,cpp}`: `ReplyLaterEntry`, `addOrOpen(fullId, due, note)`, `reschedule(id, due)`, `complete(id)`, `remove(id)`, `entries(filter)`; session-owned.
- Новый `storage/storage_reply_later.{h,cpp}`: encrypted versioned state и notified revision.
- Новый `data/data_reply_later_scheduler.{h,cpp}`: injectable clock, `reconcile(now, reason)`; aggregate due notifications.
- Новые `info/reply_later/info_reply_later_widget.{h,cpp}` и `boxes/reply_later_box.{h,cpp}`, .style; entry из меню сообщения и пользовательской навигации клиента.
- Изменить notification integration в window/notifications_manager, main/main_session ownership, lang.strings, CMake, atlas. Не перегружать existing formatted-date reminder action.
- Tests: `tests/wicked_client/reply_later_tests.cpp`, `reply_later_scheduler_tests.cpp`; native UI/restart overlay.

## Этапы

- [ ] RED: add/reschedule/done/remove, повтор pending fullId открывает ту же запись, другой аккаунт изолирован, note/5000 cap, cleanup только done. Реализовать store и session service.
- [ ] RED: «через час» = +3600 секунд; завтра 09:00 считается в timezone; несуществующее/двойное DST-время следует spec. UTC deadline не меняется при смене timezone. Реализовать функции расчёта с фиксированными часами тестов.
- [ ] RED: due показывается один раз/revision; отметка persisted до уведомления; sleep/restart объединяют overdue; перенос разрешает одно следующее уведомление; OS suppression не вызывает повторную лавину. Реализовать scheduler и reconciliation с injectable clock, не тестами на реальном ожидании.
- [ ] Добавить context action на обычное доступное сообщение без требования распознанной даты; варианты +1 час/завтра09/выбрать, заметка. Никакой автоматической пересылки в Избранное.
- [ ] Добавить список overdue/today/all, Open/Reschedule/Done/Delete и placeholder для недоступного сообщения. Preview брать из текущих доступных данных; не сохранять скрытую вечную копию исходника.
- [ ] Подключить native notifications: generic при lock/streamer, account-bound переход по клику без угадывания активной сессии. Если аккаунт неактивен, отложить его reconciliation до активации, не переключать аккаунт автоматически.
- [ ] GREEN: native `--group reply-later`, `--group reply-later-scheduler`; restart/lock/resume, недоступный исходник, keyboard/scale и streamer UI. Подтвердить отсутствие исходящих Telegram RPC при add/done, existing server reminder по-прежнему работает отдельно.
- [ ] Debug build, справка о local-only/пропущенных уведомлениях, review и отдельный коммит D.

## Готово, когда

Список устойчив к restart/sleep и часам, данные разделены по аккаунтам, уведомления не повторяются бесконтрольно и работа со списком сама не пишет собеседнику.
