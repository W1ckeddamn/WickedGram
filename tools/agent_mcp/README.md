# WickedGram MCP

Универсальный MCP-сервер для агентов с поддержкой stdio MCP. Использует существующий вход в запущенном WickedGram через локальный AI Agent Bridge. Дополнительный вход в Telegram и Telegram API ID не нужны.

## Установка

Нужен Python 3.11 или новее. В PowerShell:

```powershell
& 'D:\WickedGram\tools\agent_mcp\start.ps1' -Setup
```

Если системный Python не подходит, передайте `-Python 'C:\path\to\python.exe'`. Зависимости ставятся в локальную `.venv`, без изменения системного окружения. Официальный MCP SDK закреплён на совместимой ветке v1 (`mcp<2`).

Включите AI Agent Bridge в дополнительных настройках WickedGram (раздел профилей доступа). При использовании стандартного локального профиля клиент автоматически экспортирует секрет и порт в `tdata\wickedgram_agent.local.json` (устаревший формат `tdata\wickedgram_agent.json` автоматически мигрируется). Укажите путь к этому файлу именно работающего клиента, например:

```powershell
& 'D:\WickedGram\tools\agent_mcp\start.ps1' -Config 'D:\WickedGram-dev\tdata\wickedgram_agent.local.json' -Check
```

Проверка выводит только доступность моста, наличие входа, режим доступа и активную версию API (`1` или `2`). Она не отправляет сообщения и не показывает токен или личные данные аккаунта.

## Подключение агента

Пример стандартного JSON-конфига — `mcp.example.json`. Перенесите запись `wickedgram` в настройки MCP своего агента, исправьте пути и перезапустите подключение. Конкретное имя файла и формат верхнего уровня зависят от приложения. Сервер можно запускать напрямую:

```powershell
& 'D:\WickedGram\tools\agent_mcp\.venv\Scripts\python.exe' 'D:\WickedGram\tools\agent_mcp\server.py' --config 'D:\WickedGram-dev\tdata\wickedgram_agent.local.json'
```

Обычный запуск ожидает MCP-запросы по stdin; отсутствие текста в терминале нормально. stdout используется только для протокола, диагностика идёт в stderr. При старте сервер опрашивает `GET /api/v2/capabilities`: если подключён старый мост v1 (`404`), инструменты v2 не регистрируются, и скрытого отката на локальный кэш не происходит.

Для клиентов с TOML-конфигурацией используйте эквивалентную запись:

```toml
[mcp_servers.wickedgram]
command = 'D:\WickedGram\tools\agent_mcp\.venv\Scripts\python.exe'
args = ['D:\WickedGram\tools\agent_mcp\server.py']

[mcp_servers.wickedgram.env]
WICKEDGRAM_CONFIG = 'D:\WickedGram-dev\tdata\wickedgram_agent.local.json'
WICKEDGRAM_READ_ONLY = 'false'
```

## Инструменты

| Инструмент | Версия | Возможность |
| --- | --- | --- |
| `get_capabilities` | v1/v2 | Поддерживаемые функции, активная версия API и ограничения |
| `get_status` | v1/v2 | Статус моста и активный аккаунт |
| `list_chats` | v1/v2 | Загруженные чаты, поиск по имени, непрочитанное, страницы |
| `get_chat` | v1/v2 | Метаданные чата |
| `get_messages` | v1/v2 | Загруженные сообщения (кэш, до 100), фильтры before/after |
| `search_messages` | v1/v2 | Поиск подстроки в локальном кэше (до 100), включая кириллицу |
| `get_unread_summary` | v1/v2 | Чаты с непрочитанным и последние превью |
| `wait_for_events` | v1/v2 | Новые сообщения за ограниченный интервал (без replay) |
| `get_cloud_history` | v2 | Пагинированная облачная история чата через Telegram API |
| `search_cloud_messages` | v2 | Облачный поиск сообщений чата через Telegram API |
| `download_attachment` | v2 | Скачивание вложения в staging-каталог моста (`artifact` + SHA-256) |
| `get_operation` | v2 | Статус и результат асинхронной операции (`202 Accepted`) |
| `cancel_operation` | v2 | Отмена ожидающей или выполняющейся операции |
| `send_message` | v1/v2 | Текст и ответы через `reply_to` (скрывается в read-only) |
| `send_file` | v2 | Отправка файла с машины клиента из разрешённых корней (скрывается в read-only) |
| `mark_read` | v1/v2 | Отметка чата прочитанным |
| `send_typing` | v1/v2 | Индикатор набора текста |
| `open_chat` | v1/v2 | Открытие чата в окне WickedGram |

Используйте строковые `chat_id` из `list_chats`: это внутренние PeerId Telegram Desktop, они отличаются от ID Bot API. Начните с `get_capabilities` и `get_status`. Например: «Найди чат проекта и покажи облачную историю», «Найди слово “релиз” через `search_cloud_messages`», «Скачай вложение из сообщения 123».

## Границы возможностей и политика v2

- Кэш vs облако: `list_chats` ограничен первыми 200 загруженными чатами; `get_messages` и `search_messages` сканируют только последние 100 загруженных сообщений чата. Для постраничной загрузки и поиска на сервере Telegram используйте `get_cloud_history` и `search_cloud_messages` (HMAC-подписанный `cursor` действует 24 часа, `complete_history` всегда честно отмечен).
- Сообщения с временными локальными ID исключаются из `get_messages`/`search_messages`; их число указано в `omitted_pending_count`.
- `send_message` возвращает `delivery_status=queued` (локальная очередь); `send_file` возвращает `operation_id` и при завершении подтверждённый `server_message_id` (с идемпотентностью по `client_request_id` UUID на 24 часа — клиент MCP генерирует один UUID на вызов и не меняет его при повторной проверке операции).
- Файлы и пути: `download_attachment` сохраняет артефакты только в staging-каталоге моста (лимиты по умолчанию 50 МБ на файл, 500 МБ квота профиля, TTL 24 часа). `send_file` принимает путь на **той же машине, где запущен WickedGram**, и только внутри явно разрешённых пользователем директорий (симлинки/junctions/не-регулярные файлы отклоняются).
- События (`wait_for_events`) доступны до 30 секунд (до 100 событий), без backlog/replay. При `WICKEDGRAM_READ_ONLY=true` разрешаются v2 POST-запросы только на чтение/скачивание/отмену операции (`get_cloud_history`, `search_cloud_messages`, `download_attachment`, `cancel_operation`), а `send_file` и все мутирующие инструменты скрываются и блокируются.
- Редактирование, удаление, пересылка сообщений и администрирование групп не поддерживаются (`unsupported`).

## Настройки

| Переменная | Значение |
| --- | --- |
| `WICKEDGRAM_CONFIG` | Путь к конфигу моста; перечитывается при каждом запросе |
| `WICKEDGRAM_TOKEN` | Явная замена токена из файла |
| `WICKEDGRAM_PORT` | Замена порта; по умолчанию 40404 |
| `WICKEDGRAM_HOST` | Числовой loopback; по умолчанию 127.0.0.1 |
| `WICKEDGRAM_READ_ONLY` | `true` скрывает и блокирует инструменты изменения |

Доступ к сети ограничен loopback. Прокси из окружения и HTTP-редиректы отключены. Токен передаётся только заголовком Authorization; не помещайте его в текст поручений. Режим чтения выбирается при запуске, после его изменения перезапустите сервер. Смена токена/порта в конфиге подхватывается следующим вызовом.

Разрешение на отправку определяет агент и его настройки подтверждений; этот сервер сам не показывает диалог согласия. Для технического запрета изменений включите `WICKEDGRAM_READ_ONLY=true`.

## Проверка

```powershell
& 'D:\WickedGram\tools\agent_mcp\.venv\Scripts\python.exe' -m unittest discover -s 'D:\WickedGram\tests' -p test_agent_mcp.py -v
```

Тесты используют изолированный HTTP-сервер и настоящее MCP stdio-подключение. Они не отправляют сообщения в Telegram. Нативный клиент не требуется пересобирать.
