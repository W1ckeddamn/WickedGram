# WickedGram AI Agent Bridge: Архитектура и API

В **WickedGram Desktop** встроен локальный мост управления для внешних ИИ-агентов (**AI Agent Bridge**). Он предоставляет локальный HTTP REST API и Server-Sent Events (SSE) поток событий, позволяя автономным агентам (Claude Code, Antigravity, AutoGPT, LangChain, n8n, Python/Node.js скриптам) безопасно взаимодействовать с запущенным клиентом Telegram.

---

## 1. Архитектура и безопасность

```mermaid
flowchart LR
    A[Внешний ИИ-агент / Python CLI] <-->|HTTP REST & SSE (127.0.0.1)| B[WickedGram Agent Bridge Server]
    B <-->|Qt Signal/Slot & RPL Stream| C[Telegram Desktop Core / Data::Session]
    C <-->|MTProto| D[Telegram Cloud Servers]
```

### Принципы безопасности:
1. **Loopback Only:** Сервер слушает исключительно `127.0.0.1` (localhost). Любые внешние сетевые подключения отклоняются на уровне сокета.
2. **Bearer Token Only:** Каждый запрос обязан содержать заголовок `Authorization: Bearer <token>`. Передача токена через query-параметр (`?token=...`) запрещена.
3. **Запрет браузерных запросов:** Запросы с заголовком `Origin` отклоняются (`403`), wildcard CORS (`Access-Control-Allow-Origin: *`) отсутствует.
4. **Ограничения HTTP-парсера:** Максимум 16 KiB на заголовки (`431`), 64 KiB на JSON-тело (`413`), 5 секунд на сборку запроса (`408`); неоднозначный `Content-Length`, `Transfer-Encoding: chunked` и не-объектный JSON отклоняются (`400`).
5. **Профили, привязка к аккаунту и ACL:** Конфигурация версии 2 хранится атомарно (через `QSaveFile`) в `tdata/wickedgram_agent.json` и содержит только SHA-256 хеши токенов (`token_hash`). Профиль привязан к `account_id`, действует только когда этот аккаунт активен (`403 account_inactive`), и по умолчанию не имеет доступа ни к одному чату. Запрещённый чат не отличается от отсутствующего (`404 not_found`).
6. **Миграция со старого общего токена:** При обнаружении старого файла конфигурации с полем `"token"` старый токен автоматически **не** получает доступ; клиент очищает открытый токен и показывает в настройках уведомление «Access setup required» («Требуется настройка доступа»). Пользователь создаёт профиль, выдаёт нужные чаты и права, экспортирует `*.local.json` (формата `enabled/port/token`) и указывает его путь в `WICKEDGRAM_CONFIG`.
7. **Управление только через GUI:** В разделе *Настройки -> Продвинутые настройки -> WickedGram AI Agent Bridge* доступно создание/настройка профилей, выбор аккаунта, чатов, прав, папок отправки и смена/экспорт токена.

---

## 2. Конфигурация (`tdata/wickedgram_agent.json`)

```json
{
  "version": 2,
  "enabled": true,
  "port": 40404,
  "legacy_migration_required": false,
  "profiles": [
    {
      "id": "prof_1a2b3c4d",
      "name": "Project Assistant",
      "account_id": "123456789",
      "enabled": true,
      "token_hash": "<sha256-hex>",
      "allowed_chats": [
        {
          "peer_id": "987654321",
          "permissions": ["history.read", "messages.search"]
        }
      ],
      "upload_roots": []
    }
  ]
}
```

Экспортированный файл для внешнего адаптера (`*.local.json`, не отслеживается в git):
```json
{
  "enabled": true,
  "port": 40404,
  "token": "wg_agent_..."
}
```

---

## 3. Спецификация REST API

Все ответы возвращаются в формате `application/json; charset=utf-8`.

### `GET /api/status`
Возвращает статус моста, идентификатор профиля и привязанный `account_id` без раскрытия телефона или чужих чатов.

**Пример ответа:**
```json
{
  "status": "ok",
  "client": "WickedGram Desktop",
  "bridge_listening": true,
  "bridge_port": 40404,
  "logged_in": true,
  "account_active": true,
  "profile_id": "prof_1a2b3c4d",
  "account_id": "123456789"
}
```

> **Примечание:** Устаревшие маршруты `/api/user/regdate`, `/api/settings/backup/export` и `/api/settings/backup/import` закрыты для профилей агентов (`403 unsupported_for_agent`).

---

### `GET /api/v2/capabilities`
Возвращает версию API (`2`), поддерживаемые возможности (`features`), лимиты (`limits`), разрешения профиля и привязанный `account_id` без раскрытия телефона или списка чужих чатов.

### `GET /api/v2/operations/{id}`
Возвращает состояние асинхронной операции (`queued`, `running`, `succeeded`, `failed`, `cancelled`, `unknown`) и её результат при повторной проверке ACL. Чужой или истёкший `operation_id` возвращает `404 not_found`.

### `POST /api/v2/operations/{id}/cancel`
Отменяет операцию. Если запись уже была передана в Telegram (`dispatched`), операция переводится в состояние `unknown` с кодом `delivery_unknown` без обещания отмены на сервере.

### `POST /api/v2/history`
Создаёт асинхронную операцию чтения облачной истории (`202` + `operation_id`). Тело: `{ "chat_id": "...", "limit": 50, "cursor": "..."? }`. Возвращает сообщения в порядке возрастания внутри страницы, `source: "telegram"`, `next_cursor`, `exhausted`, `complete_history: false`. Не помечает сообщения прочитанными.

### `POST /api/v2/search`
Создаёт асинхронную операцию облачного поиска внутри одного разрешённого чата (`202` + `operation_id`). Тело: `{ "chat_id": "...", "query": "...", "limit": 50, "cursor": "..."? }`. Требует `history.read` + `messages.search`. Подписанный HMAC-курсор привязан к профилю, аккаунту, чату, типу запроса и поисковой строке (TTL 24 часа).

### `POST /api/v2/files/download`
Создаёт асинхронную операцию скачивания вложения (`202` + `operation_id`). Тело: `{ "chat_id": "...", "message_id": 4051, "media_kind": "document" | "photo" }`. Требует `history.read` + `attachments.read`. Лимиты: до 50 MiB на файл, до 500 MiB staging на профиль, до 2 одновременных передач на профиль, TTL артефакта 24 часа. Защищённый и view-once контент отклоняется (`protected_content`).

### `POST /api/v2/files/send`
Создаёт асинхронную операцию отправки файла (`202` + `operation_id`). Тело: `{ "chat_id": "...", "source_path": "...", "kind": "document" | "photo", "caption": "...", "reply_to": 4051?, "client_request_id": "<uuid>" }`. Требует `messages.send` + `files.send` и `source_path` внутри выбранных в GUI папок отправки. Повтор того же `client_request_id` с тем же JSON возвращает исходную запись без повторной отправки; другой JSON с тем же UUID возвращает `409 conflict`. Журнал `tdata/wickedgram_agent/operations.json` хранит только хеши/идентификаторы на срок 24 часа (до 10 000 записей). `succeeded` возвращается только после получения `server_message_id` от Telegram.

---

### `GET /api/chats`
Получить список активных диалогов из списка чатов.

**Параметры запроса (Query):**
* `limit` (int, default: 50, max: 200) — количество чатов.
* `query` (string, optional) — поиск по названию или username.

**Пример ответа:**
```json
{
  "status": "ok",
  "count": 1,
  "chats": [
    {
      "id": "987654321",
      "title": "Project Discussions",
      "type": "supergroup",
      "username": "project_group",
      "unread_count": 3,
      "last_message": {
        "id": 4051,
        "date": 1730424000,
        "out": false,
        "text": "Latest update deployed",
        "from_name": "Alice"
      }
    }
  ]
}
```

---

### `GET /api/chats/{chat_id}`
Получить детальные метаданные конкретного чата.

---

### `GET /api/chats/{chat_id}/messages`
Получить последние сообщения из выбранного диалога.

**Параметры:**
* `limit` (int, default: 30, max: 100) — количество сообщений.

**Пример ответа:**
```json
{
  "status": "ok",
  "chat_id": "987654321",
  "count": 2,
  "messages": [
    {
      "id": 4050,
      "date": 1730423900,
      "out": true,
      "text": "What is the status?",
      "unread": false,
      "from_id": "123456789",
      "from_name": "You",
      "has_media": false
    },
    {
      "id": 4051,
      "date": 1730424000,
      "out": false,
      "text": "Latest update deployed",
      "unread": true,
      "from_id": "555555555",
      "from_name": "Alice",
      "reply_to_id": 4050,
      "has_media": false
    }
  ]
}
```

---

### `POST /api/chats/{chat_id}/messages`
Отправить текстовое сообщение в чат.

**Тело запроса (JSON):**
```json
{
  "text": "Ответ от ИИ-агента",
  "reply_to": 4051
}
```

**Ответ:**
```json
{
  "status": "ok",
  "chat_id": "987654321",
  "sent": true
}
```

---

### `POST /api/chats/{chat_id}/read`
Пометить входящие сообщения в чате прочитанными.

**Ответ:**
```json
{
  "status": "ok",
  "chat_id": "987654321",
  "marked_read": true
}
```

---

### `POST /api/chats/{chat_id}/typing`
Отправить статус набора текста в чат.

---

### `POST /api/ui/open_chat`
Переключить фокус графического окна WickedGram на указанный чат.

**Тело запроса (JSON):**
```json
{
  "chat_id": "987654321"
}
```

---

### `GET /api/events` (Server-Sent Events)
Потоковый SSE-канал в реальном времени. Агент подключается к эндпоинту и непрерывно получает события появления новых сообщений без polling-запросов.

**Пример события:**
```http
event: message
data: {"event":"new_message","id":4052,"chat_id":"987654321","chat_title":"Project Discussions","from_id":"555555555","from_name":"Alice","text":"Can you summarize this?","date":1730424100,"out":false}
```

---

## 4. Консольная утилита `agent.exe`

В комплекте с WickedGram Desktop поставляется нативный C++ бинарник `agent.exe` (располагается в папке приложения рядом с `Telegram.exe`). Он работает автономно без Python и внешних зависимостей, используя системный стек Windows `WinHttp`:

```bash
# Проверить статус моста и профиля
agent.exe status

# Получить список недавних чатов
agent.exe chats list --limit 10

# Прочитать последние сообщения
agent.exe messages get 987654321 --limit 15

# Отправить сообщение
agent.exe messages send 987654321 "Hello from AI Agent!"

# Оценить дату регистрации аккаунта по ID
agent.exe regdate 123456789

# Экспорт / импорт бэкапа настроек
agent.exe backup export
agent.exe backup import

# Слушать входящие сообщения в реальном времени (SSE, только Authorization: Bearer)
agent.exe events listen

# Команды Agent Platform v2 (конфиг ищется в wickedgram_agent.local.json или передаётся через --config)
agent.exe --config tdata\wickedgram_agent.local.json capabilities
agent.exe history 987654321 --limit 50
agent.exe search 987654321 "release" --limit 20
agent.exe download 987654321 4052 --kind document
agent.exe send-file 987654321 "C:\allowed\report.pdf" --kind document
agent.exe ops get <operation_id>
agent.exe ops cancel <operation_id>
```

---

## 5. Пример интеграции на Python

```python
import json
import urllib.request

TOKEN = "wg_agent_..."
PORT = 40404

def send_telegram_message(chat_id: str, text: str):
    url = f"http://127.0.0.1:{PORT}/api/chats/{chat_id}/messages"
    req = urllib.request.Request(
        url,
        data=json.dumps({"text": text}).encode("utf-8"),
        headers={
            "Authorization": f"Bearer {TOKEN}",
            "Content-Type": "application/json"
        },
        method="POST"
    )
    with urllib.request.urlopen(req) as resp:
        return json.loads(resp.read().decode("utf-8"))

print(send_telegram_message("987654321", "Processed by AI model!"))
```

---

## 6. Agent Platform v2 (асинхронные операции, облачная история, файлы и MCP)

В версии v2 нативный мост переходит на профили доступа (PBKDF2/HMAC-SHA256 токены в `tdata/wickedgram_agent.json` с автомиграцией legacy v1 и локальным экспортом клиентского конфига в `tdata/wickedgram_agent.local.json`), строгую проверку HTTP-заголовков (`Authorization: Bearer` без query-параметров и cross-origin запросов) и модель асинхронных операций (`202 Accepted`):

- `GET /api/v2/capabilities` — активный профиль, доступные фичи (`cloud_history`, `cloud_search`, `file_download`, `file_send`), числовые лимиты. Старые мосты v1 отвечают `404`.
- `POST /api/v2/history` / `POST /api/v2/search` — постраничная загрузка и поиск по облачной истории Telegram через MTProto с 24-часовым HMAC-курсором (`8` операций на профиль / `32` всего; перегрузка возвращает `429 busy`).
- `GET /api/v2/operations/{id}` / `POST /api/v2/operations/{id}/cancel` — опрос состояния (`queued`, `running`, `succeeded`, `failed`, `cancelled`) и отмена.
- `POST /api/v2/files/download` — скачивание вложений (до 50 МБ / 500 МБ квоты на профиль, TTL 24 часа) в изолированный staging-каталог внутри `tdata/wickedgram_agent/downloads/`.
- `POST /api/v2/files/send` — отправка локальных файлов только из разрешённых корней профиля (без симлинков/reparse-point и спецфайлов) с обязательным UUID `client_request_id` и журналом идемпотентности (`operations.json`, TTL 24 часа, `409 conflict` при несовпадении параметров).

MCP-сервер (`tools/agent_mcp/server.py`) при запуске проверяет `/api/v2/capabilities`: на мосте v2 открываются инструменты `get_cloud_history`, `search_cloud_messages`, `download_attachment`, `send_file`, `get_operation` и `cancel_operation`, а на старом мосте v1 они скрываются без скрытого отката на локальный кэш. В режиме `WICKEDGRAM_READ_ONLY=true` разрешаются чтение/поиск/скачивание/отмена, но скрываются и блокируются `send_file` и остальные мутирующие операции.
