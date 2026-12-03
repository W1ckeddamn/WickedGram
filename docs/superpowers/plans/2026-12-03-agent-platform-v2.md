# WickedGram Agent Platform v2 — Implementation Plan

> **For agentic workers:** выполнять по этапам через executing-plans; начинать с тестов. Пользователь запросил план, выполнение этого файла ещё не начато. Названия этапов здесь не являются записями очереди ai-tdesktop.

**Goal:** Агент читает облачную историю и работает с файлами только в разрешённых пользователем чатах.

**Architecture:** C++-мост проверяет профиль, аккаунт и ACL, создаёт асинхронную операцию и использует существующие API/transfer-службы клиента. MCP остаётся тонким адаптером; права не зависят от его добросовестности.

**Tech Stack:** существующий C++/Qt/MTProto-клиент; Python 3.11+, текущие mcp v1 и HTTPX; JSON-конфиг через QSaveFile. Без отдельной MTProto-сессии, без новой базы содержимого переписок.

**Spec:** [Проект решения](../specs/2026-12-03-agent-platform-v2-design.md). Его числовые лимиты и семантика API обязательны для реализации. Это новый этап после кешированного MCP, а не описание уже выполненной работы.

## Global Constraints

- Проверка ACL выполняется нативно для v1, v2, SSE, файлов и статусов операций; никакого обхода через CLI или старый token query.
- Привязка профиля к аккаунту; при смене активного аккаунта не переключать отправителя автоматически.
- Лимиты из spec: 100 сообщений/страница; JSON 4 MiB; 8/32 активных операций; чтение 30 секунд, файл 300 секунд; файл 50 MiB, staging 500 MiB и 2 передачи/профиль.
- История не помечает сообщения прочитанными. Серверный ID подтверждает принятие Telegram, не прочтение адресатом.
- Существующие имена MCP сохраняют кешированную семантику. Новые cloud/file tools объявлять только по v2 capabilities.
- Изменения Windows-текста: CRLF, UTF-8 без BOM. Не изменять пользовательские иконки, не удалять tdata, не делать Release-сборку.
- Продуктовые компоненты не зависят от test/. Новые API-службы — в api/, оркестрация/права — в agent_bridge/, файловые primitives — в storage/ или core/ по atlas. Обновить SourceFiles/AGENTS.md для нового owning area.
- Тесты личные сообщения не отправляют. Живая запись — только в тестовом аккаунте/чате с явными fixture prerequisites.

## Review Focus

1. Запрет доступа должен распространяться на превью/SSE/старые маршруты и уже завершённую операцию.
2. Смена аккаунта/отзыв токена во время callback не должен приводить к UAF, утечке или отправке от другого аккаунта.
3. Короткая, пустая, перекрывающаяся и изменённая RPC-страницы должны давать корректные курсоры без пропуска границы.
4. Junction/symlink, подмена источника и частичная загрузка не должны обходить файловые права или объявляться успехом.
5. Повтор ключа после 10 минут/рестарта/исчезновения исходника не должен повторно отправлять файл или терять известный серверный ID.

## Карта файлов и границ

Все новые пути ниже — предлагаемые точки размещения; существующие сигнатуры API сверены с исходниками. При реализации читать ближайшие area maps.

| Компонент | Файлы |
| --- | --- |
| Профили и ACL | новые `Telegram/SourceFiles/agent_bridge/agent_policy.{h,cpp}`; существующие agent_settings, agent_server, agent_bridge, agent_bridge_box |
| Операции/идемпотентность | новые `agent_bridge/agent_operations.{h,cpp}`, `agent_operation_journal.{h,cpp}` |
| История/поиск | новые `api/api_agent_history.{h,cpp}`; общий JSON serializer `agent_bridge/agent_serialization.{h,cpp}` |
| Файлы | новые `agent_bridge/agent_files.{h,cpp}`; безопасное открытие/staging `storage/storage_agent_files.{h,cpp}`; узкое событие результата отправки в api/ при необходимости |
| UI | agent_bridge_box; новый `agent_bridge/agent_bridge.style`; `Telegram/Resources/langs/lang.strings` |
| Native tests | новый самостоятельный target `agent_bridge_tests`, sources в `tests/agent_bridge/`; testagent overlay для сквозных RPC/GUI-сценариев |
| MCP | tools/agent_mcp/client.py, server.py, README.md, mcp.example.json; tests/test_agent_mcp.py |
| Сборка/доки | Telegram/CMakeLists.txt, SourceFiles/AGENTS.md, docs/ai_agent_bridge.md |

Общие native interfaces: `Principal{profileId, accountId}`, `ChatPermission`, `Policy::authorize(principal, peerId, permission)`, `OperationId` как непрозрачная строка. `OperationManager::create(principal, kind)`, `snapshot(principal, id)`, `cancel(principal, id)`; результат сериализуется по spec. Подробные C++-типы реализации определяет исполнитель, сохраняя эти роли и единую проверку прав.

## Этап 0. Воспроизводимый нативный запуск — P0

**Результат:** известно, как собрать и запустить именно этот checkout. Причина отсутствия моста установлена, а не замаскирована переписыванием конфигурации.

- [ ] Снять исходное состояние git и проверить зависимости, submodules, установленный toolchain и layout по AGENTS.md/docs/building-win.md. Зафиксировать фактический исполняемый файл, рабочую папку и место tdata без вывода секретов.
- [ ] Разобрать завершение установленного WickedGram с кодом 0: single-instance, рабочий каталог, состояние включения bridge, лог listen/bind. Не завершать чужой Telegram-процесс и не сбрасывать профиль.
- [ ] Сопоставить отличающиеся требования VS в AGENTS.md и building-win.md с prepare-скриптом и реально доступным окружением. При несовместимости записать конкретный blocker; не угадывать версию Qt/компилятора.
- [ ] Подготовить Debug build tree по инструкции проекта. Проверить `cmake --build out --config Debug --target Telegram`; успех — exit 0 и реально обновлённый бинарник, затем `start.ps1 -Config <проверенный-config> -Check` → `bridge=ok`.
- [ ] Сохранить краткую воспроизводимую процедуру в docs/ai_agent_bridge.md. При blocker последующие проектные этапы можно уточнять, но нативную реализацию не объявлять проверенной.

## Этап 1. Профили, права и закрытие обходов — P0

**Produces:** Principal, Policy, сериализуемый versioned config, профильный токен, native test target. **Consumes:** известная сессия из этапа 0.

- [ ] Сначала добавить исполняемые тесты `policy_tests.cpp`, `http_server_tests.cpp` в новом target: deny по умолчанию; разные профили/аккаунты; разрешение чтения без отправки; фильтрация до limit; malformed JSON/Content-Length; 16 KiB/64 KiB/5 секунд; отсутствие secret в ответах. Убедиться, что отсутствие новой реализации даёт ожидаемый FAIL.
- [ ] Реализовать principal resolution по хешу токена, атомарную миграцию конфига и централизованный ACL. Убрать query-token и wildcard CORS, отклонять Origin. Не добавлять административный HTTP endpoint.
- [ ] Пропустить все старые маршруты через authorizer. Status без лишней информации; regdate/backup запретить профилям. SSE хранит principal подписчика и фильтрует до сериализации.
- [ ] Добавить native проверки: запретный ID выглядит как отсутствующий; чужие превью/счётчики/события не выходят наружу; разрыв SSE после revoke; старый токен не даёт доступ; активный другой аккаунт → account_inactive.
- [ ] Расширить BridgeBox: создать/выбрать профиль, account/chat selection, права и upload roots, отключить/rotate/export. Экспорт `*.local.json` не попадёт в git. Локализовать строки и стили; старую широкую конфигурацию не включать автоматически.
- [ ] Проверить GUI через native harness, не тестировать строки исходников. Обновить atlas и справку миграции.
- [ ] GREEN: `cmake --build out --config Debug --target Telegram agent_bridge_tests`, затем фактический путь нового `agent_bridge_tests.exe --group policy` и `--group http` → exit 0. Зафиксировать отдельный коммит только изменённых файлов этапа.

## Этап 2. Асинхронные операции и capabilities — P0

**Consumes:** Principal/Policy. **Produces:** OperationManager, JSON operation envelope, profile-specific capabilities, session-bound cancellation.

- [ ] RED: `operation_tests.cpp` — создать 8 операций профиля, девятая → busy; общий максимум 32; чужой ID → 404; неактивная сессия не dispatch; disconnect HTTP не отменяет принятую запись; revoke/session switch запрещает выдачу старого результата; таймаут чтения 30 секунд. Использовать внедряемые часы и RPC-dispatch boundary вместо медленного ожидания.
- [ ] Реализовать состояния по spec и маршруты capabilities/get/cancel. На запрос создания 202, на статус 200. Добавить HttpStatusText для 202/409/413/429 и единый безопасный error envelope.
- [ ] Делать отложенные callback session-owned через MTP::Sender/lifetime guard; cancel до dispatch отличается от unknown после dispatch. Повторное чтение результата снова проходит ACL.
- [ ] Ответы операции ограничить 4 MiB; при слишком большом сообщении завершать `result_too_large`, не обрезать молча текст и не обозначать страницу полной.
- [ ] GREEN: native `--group operations`; тесты response envelopes через реально поднятый QTcpServer. События и лимиты не должны блокировать UI. Отдельный коммит этапа.

## Этап 3. Облачная история и поиск — P1

**Consumes:** operation lifecycle, Policy. **Produces:** Api::AgentHistory, cloud result envelope и cursor codec; history/search routes.

- [ ] RED: `history_tests.cpp` + RPC-fixture cases. Последние IDs 105..101 → первая страница отображается 101..105, cursor идёт к 100; следующая страница не повторяет 101. Короткая непустая страница оставляет cursor; пустая устанавливает exhausted. Новый ID 106 не попадает в продолжение старого обхода.
- [ ] Добавить отрицательные случаи: подмена chat/profile/account/query в cursor, истечение 24 часов, отсутствие продвижения, FloodWait, доступ отозван перед callback, peer без открытого окна, channelMessages/users/chats, service/empty messages, no automatic mark-read.
- [ ] Реализовать `Api::AgentHistory` через существующую session API и local TL schema. Не вызывать UI-oriented search manager как единственный источник ошибок. Разрешать peer из штатных данных аккаунта; не ограничивать выбор History::blocks.
- [ ] Реализовать HMAC cursor и маршруты `POST /api/v2/history`, `/search`. History и search внутри одного allowlisted peer; forum topic_id — метаданные. Сервис не обещает глобальный поиск или объединение мигрировавших групп.
- [ ] Добавить сериализатор server-ID/metadata/media refs, общую обработку вариантов RPC и безопасные ошибки. Пустой кеш при непустом RPC — полноценный положительный тест новой функции.
- [ ] GREEN: native `--group history` и RPC harness; Debug build. Отдельный коммит этапа с обновлением API-документации.

## Этап 4. Файловая политика и скачивание — P1

**Consumes:** profile roots, operations, cloud message resolution. **Produces:** private staging, artifact metadata и download operation.

- [ ] RED: `file_policy_tests.cpp` — source вне roots, `..`, junction/reparse, каталог/спецфайл, слишком большой файл, заполненный staging, неправильный владелец artifact. Проверять реальный файловый эффект во временной папке, не наличие строки в коде.
- [ ] RED: `download_tests.cpp` — разрешённый документ/фото, file_reference refresh, неизвестный message, protected/view-once, отмена и неполная загрузка. Ни один отказ не создаёт готовый artifact.
- [ ] Реализовать безопасное файловое открытие и staging в storage/, уникальные `.part`, atomic publish и ограничения 50/500 MiB, 2 concurrent transfers. Очистка только owned артефактов; исходники пользователя сохраняются. Права повторно проверяются при выдаче пути.
- [ ] Реализовать download operation через штатные DocumentData/photo loaders с origin сообщения. Progress отражает фактический loader, а `succeeded` появляется только при полной записи и проверке размера.
- [ ] Проверить SHA-256 результата против fixture, restart cleanup/24h TTL, поведение при отзыве ACL. Из GUI выбрать корни загрузок/отправки без выдачи всего диска автоматически.
- [ ] GREEN: native `--group file-policy`, `--group downloads`, RPC harness. Отдельный коммит этапа.

## Этап 5. Отправка файла и защита от повторов — P1

**Consumes:** file staging, operation manager, files.send/messages.send. **Produces:** durable idempotency journal и send operation с terminal server ID.

- [ ] RED: `send_file_tests.cpp` — document/photo, caption/reply, отказ send rights, source подменён после открытия; фактически отправляются staged-байты. Успех upload без server ID не даёт succeeded.
- [ ] RED: `journal_tests.cpp` — один UUID + тот же JSON после удаления исходника/10 минут/рестарта возвращает ту же запись без повторного send; другой JSON с UUID → 409; новый UUID фиксирует новый staged SHA-256; незавершённый dispatch после crash → unknown; запись журнала не удалась/10 000 ключей → отказ до RPC.
- [ ] Реализовать журнал через QSaveFile с TTL 24 часа, metadata/tombstones из spec. Сначала сверять существующий ключ и policy, не требовать заново открыть исходник для повтора. Предварительная reservation и file hash фиксируются до dispatch.
- [ ] Подготовить PreparedList со staging-копией, передать ApiWrap::sendFiles. Добавить production completion seam в owning api-компоненте только если текущего события с server message_id нет; никакого debug-state в production headers.
- [ ] Terminal result содержит server message_id и принятие Telegram. Не называть это прочтением. Cancel/timeout после dispatch не повторяет файл автоматически и не обещает отмену на сервере.
- [ ] GREEN: native `--group send-file`, `--group journal`, integration fixture. Отдельный коммит этапа.

## Этап 6. MCP, совместимость и приёмка — P1

**Consumes:** проверенный v2 API. **Produces:** новые MCP tools, обновлённая инструкция и acceptance report.

- [ ] RED в tests/test_agent_mcp.py: v2 discovery, 202 → polling → result, typed errors/429, отсутствие tools на v1, отмена, read-only допускает cloud-read/download POST, но запрещает send и прочие изменения. Сохраняются кешированные get_messages/search_messages.
- [ ] Расширить BridgeClient: `capabilities()`, `start_operation(kind, body)`, `get_operation(id)`, `cancel_operation(id)`, cloud/file helpers. Обработать 202 и дедлайны без повторения POST-send. Не сохранять секреты/бинарные данные в stdout; request UUID генерируется один раз на исходное поручение, а не на каждый transport retry.
- [ ] Зарегистрировать 6 новых tools из spec с правильными readOnly/idempotent annotations. На старом bridge явно показать unsupported; временная недоступность — диагностируемая ошибка, не скрытый кешированный ответ.
- [ ] Провести stdio integration: реальный MCP клиент вызывает cloud search и download, а не напрямую Python-метод. Отдельно пройти send против контролируемого native fixture.
- [ ] Выполнить `tools\agent_mcp\.venv\Scripts\python.exe -m unittest discover -s tests -q`; сохранить число прошедших/пропущенных/упавших тестов. Python mocks отдельно от native evidence.
- [ ] Прогнать все native groups, Debug build и testagent scenario: закрытый ранее чат/старое сообщение, запрещённый соседний чат, файл с проверенной суммой, одна отправка с server ID, смена аккаунта и revoke в полёте. Сценарий строить по test/README.md и RPC helper contracts; overlay не коммитить как постоянный test_scenario.
- [ ] Обновить docs/ai_agent_bridge.md, tools/agent_mcp/README.md и example config: миграция, границы истории, пути на машине клиента, ошибки, TTL, приёмка. Снимки GUI проверить визуально.
- [ ] Проверить CRLF/no BOM, git diff --check и независимое review всего диапазона без пользовательских иконок. Если native build/live scenario недоступен, явно отметить blocker; не заменять его Python-green.

## Зависимости и точки поставки

```text
0 запуск → 1 права → 2 операции → 3 история → 4 скачивание → 5 отправка → 6 MCP/приёмка
```

После 1 можно отдельно поставить ограниченный существующий MCP с миграцией прав. После 3 — облачное чтение/поиск с тестами. После 4 — скачивание; после 5 — отправку. В каждом промежуточном выпуске capabilities рекламирует только проверенные функции.

Сначала выполнять последовательно в этом checkout, сохраняя текущие изменения. Изоляцию/ветку и способ коммитов определить перед началом реализации по правилам проекта. Ни сборка, ни изменения продукта, ни настройки аккаунта на этапе подготовки этого плана не выполнялись.

## Следующие отдельные улучшения

Приоритет после v2: журнал действий и черновики согласования; затем replay событий; затем редактирование/пересылка/реакции. Семантический поиск, сводки и расшифровка потребуют отдельного решения о локальной обработке/внешних моделях и хранении данных. Они не скрыты внутри текущего объёма.
