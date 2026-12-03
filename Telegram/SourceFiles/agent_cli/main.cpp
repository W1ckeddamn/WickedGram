/*
This file is part of WickedGram,
an open-source fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/

#include <windows.h>
#include <winhttp.h>
#include <objbase.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "ole32.lib")

namespace {

std::wstring ToWString(const std::string &str) {
	if (str.empty()) {
		return std::wstring();
	}
	const int size = MultiByteToWideChar(CP_UTF8, 0, str.data(), int(str.size()), nullptr, 0);
	std::wstring result(size, 0);
	MultiByteToWideChar(CP_UTF8, 0, str.data(), int(str.size()), &result[0], size);
	return result;
}

std::string ToString(const std::wstring &wstr) {
	if (wstr.empty()) {
		return std::string();
	}
	const int size = WideCharToMultiByte(CP_UTF8, 0, wstr.data(), int(wstr.size()), nullptr, 0, nullptr, nullptr);
	std::string result(size, 0);
	WideCharToMultiByte(CP_UTF8, 0, wstr.data(), int(wstr.size()), &result[0], size, nullptr, nullptr);
	return result;
}

std::string EscapeJsonString(const std::string &src) {
	std::string res;
	res.reserve(src.size() + 16);
	for (char c : src) {
		switch (c) {
		case '\"': res += "\\\""; break;
		case '\\': res += "\\\\"; break;
		case '\b': res += "\\b"; break;
		case '\f': res += "\\f"; break;
		case '\n': res += "\\n"; break;
		case '\r': res += "\\r"; break;
		case '\t': res += "\\t"; break;
		default: res += c; break;
		}
	}
	return res;
}

std::string UrlEncode(const std::string &value) {
	std::ostringstream escaped;
	escaped.fill('0');
	escaped << std::hex;
	for (unsigned char c : value) {
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			escaped << c;
		} else {
			escaped << '%' << (int)c;
		}
	}
	return escaped.str();
}

struct Config {
	int port = 40404;
	std::string token;
};

std::string ReadFileContent(const std::wstring &path) {
	std::ifstream file(path, std::ios::binary);
	if (!file.is_open()) {
		return "";
	}
	std::ostringstream ss;
	ss << file.rdbuf();
	return ss.str();
}

std::string ExtractJsonStringField(const std::string &json, const std::string &key) {
	const std::string quotedKey = "\"" + key + "\"";
	size_t pos = 0;
	while ((pos = json.find(quotedKey, pos)) != std::string::npos) {
		pos += quotedKey.size();
		while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) {
			++pos;
		}
		if (pos >= json.size() || json[pos] != ':') {
			continue;
		}
		++pos;
		while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) {
			++pos;
		}
		if (pos >= json.size() || json[pos] != '\"') {
			return {};
		}
		++pos;
		std::string value;
		bool escaped = false;
		while (pos < json.size()) {
			const char ch = json[pos++];
			if (escaped) {
				value += ch;
				escaped = false;
			} else if (ch == '\\') {
				escaped = true;
			} else if (ch == '\"') {
				return value;
			} else {
				value += ch;
			}
		}
		return {};
	}
	return {};
}

int ExtractJsonIntField(const std::string &json, const std::string &key, int fallback) {
	const std::string quotedKey = "\"" + key + "\"";
	size_t pos = 0;
	while ((pos = json.find(quotedKey, pos)) != std::string::npos) {
		pos += quotedKey.size();
		while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) {
			++pos;
		}
		if (pos >= json.size() || json[pos] != ':') {
			continue;
		}
		++pos;
		int val = 0;
		if (sscanf_s(json.c_str() + pos, "%d", &val) == 1) {
			return val;
		}
		return fallback;
	}
	return fallback;
}

std::string GenerateUuid() {
	GUID guid{};
	if (FAILED(CoCreateGuid(&guid))) {
		return {};
	}
	char buf[64]{};
	std::snprintf(
		buf,
		sizeof(buf),
		"%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x",
		static_cast<unsigned long>(guid.Data1),
		guid.Data2,
		guid.Data3,
		guid.Data4[0],
		guid.Data4[1],
		guid.Data4[2],
		guid.Data4[3],
		guid.Data4[4],
		guid.Data4[5],
		guid.Data4[6],
		guid.Data4[7]);
	return std::string(buf);
}

bool LoadConfigFromFile(const std::wstring &path, Config &config) {
	const auto content = ReadFileContent(path);
	if (content.empty()) {
		return false;
	}
	const auto parsedToken = ExtractJsonStringField(content, "token");
	const auto parsedPort = ExtractJsonIntField(content, "port", 0);
	if (parsedPort > 0 && parsedPort <= 65535) {
		config.port = parsedPort;
	}
	if (!parsedToken.empty()) {
		config.token = parsedToken;
		return true;
	}
	return false;
}

Config DiscoverConfig(const std::wstring &explicitPath = L"") {
	Config config;

	// 1. Candidate configuration files (prefer v2 local config exports)
	std::vector<std::wstring> candidates;
	if (!explicitPath.empty()) {
		candidates.push_back(explicitPath);
	}
	char *envConfig = nullptr;
	size_t len = 0;
	if (_dupenv_s(&envConfig, &len, "WICKEDGRAM_CONFIG") == 0 && envConfig) {
		if (envConfig[0] != '\0') {
			candidates.push_back(ToWString(envConfig));
		}
		free(envConfig);
	}

	const std::vector<std::wstring> dirs = {
		L"tdata",
		L"../tdata",
		L"D:/WickedGram-dev/tdata",
		L"../WickedGram-dev/tdata",
		L"out/Debug/tdata",
		L"out/Release/tdata",
	};
	for (const auto &dir : dirs) {
		candidates.push_back(dir + L"/wickedgram_agent.local.json");
	}
	for (const auto &dir : dirs) {
		candidates.push_back(dir + L"/wickedgram_agent.json");
	}

	wchar_t appdata[MAX_PATH] = { 0 };
	if (GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH) > 0) {
		const auto base = std::wstring(appdata) + L"/Telegram Desktop/tdata";
		candidates.push_back(base + L"/wickedgram_agent.local.json");
		candidates.push_back(base + L"/wickedgram_agent.json");
	}

	for (const auto &path : candidates) {
		if (LoadConfigFromFile(path, config)) {
			break;
		}
	}

	// 2. Environment variable overrides
	char *envPort = nullptr;
	if (_dupenv_s(&envPort, &len, "WICKEDGRAM_AGENT_PORT") == 0 && envPort) {
		const int p = std::atoi(envPort);
		if (p > 0 && p <= 65535) {
			config.port = p;
		}
		free(envPort);
	}
	char *envToken = nullptr;
	if (_dupenv_s(&envToken, &len, "WICKEDGRAM_AGENT_TOKEN") == 0 && envToken) {
		if (envToken[0] != '\0') {
			config.token = envToken;
		}
		free(envToken);
	}

	return config;
}

struct HttpResponse {
	int statusCode = 0;
	std::string body;
	std::string error;
};

HttpResponse HttpRequest(
		const std::string &method,
		const std::string &path,
		int port,
		const std::string &token,
		const std::string &bodyJson = "") {
	HttpResponse response;

	HINTERNET hSession = WinHttpOpen(
		L"WickedGram-Agent-CLI/1.0",
		WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
		WINHTTP_NO_PROXY_NAME,
		WINHTTP_NO_PROXY_BYPASS,
		0);
	if (!hSession) {
		response.error = "WinHttpOpen failed: " + std::to_string(GetLastError());
		return response;
	}

	HINTERNET hConnect = WinHttpConnect(hSession, L"127.0.0.1", port, 0);
	if (!hConnect) {
		WinHttpCloseHandle(hSession);
		response.error = "Failed to connect to 127.0.0.1:" + std::to_string(port);
		return response;
	}

	const auto methodW = ToWString(method);
	const auto pathW = ToWString(path);

	HINTERNET hRequest = WinHttpOpenRequest(
		hConnect,
		methodW.c_str(),
		pathW.c_str(),
		nullptr,
		WINHTTP_NO_REFERER,
		WINHTTP_DEFAULT_ACCEPT_TYPES,
		0);
	if (!hRequest) {
		WinHttpCloseHandle(hConnect);
		WinHttpCloseHandle(hSession);
		response.error = "WinHttpOpenRequest failed";
		return response;
	}

	std::wstring headers = L"Accept: application/json\r\n";
	if (!token.empty()) {
		headers += L"Authorization: Bearer " + ToWString(token) + L"\r\n";
	}
	if (!bodyJson.empty()) {
		headers += L"Content-Type: application/json; charset=utf-8\r\n";
	}

	const BOOL sent = WinHttpSendRequest(
		hRequest,
		headers.c_str(),
		DWORD(headers.size()),
		bodyJson.empty() ? nullptr : (LPVOID)bodyJson.data(),
		DWORD(bodyJson.size()),
		DWORD(bodyJson.size()),
		0);

	if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
		const auto err = GetLastError();
		WinHttpCloseHandle(hRequest);
		WinHttpCloseHandle(hConnect);
		WinHttpCloseHandle(hSession);
		response.error = "Failed to communicate with WickedGram Agent Bridge on port "
			+ std::to_string(port) + " (Error code: " + std::to_string(err) + "). Is WickedGram running?";
		return response;
	}

	DWORD statusCode = 0;
	DWORD size = sizeof(statusCode);
	WinHttpQueryHeaders(
		hRequest,
		WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
		WINHTTP_HEADER_NAME_BY_INDEX,
		&statusCode,
		&size,
		WINHTTP_NO_HEADER_INDEX);
	response.statusCode = int(statusCode);

	DWORD bytesAvailable = 0;
	while (WinHttpQueryDataAvailable(hRequest, &bytesAvailable) && bytesAvailable > 0) {
		std::vector<char> buffer(bytesAvailable);
		DWORD bytesRead = 0;
		if (WinHttpReadData(hRequest, buffer.data(), bytesAvailable, &bytesRead) && bytesRead > 0) {
			response.body.append(buffer.data(), bytesRead);
		}
	}

	WinHttpCloseHandle(hRequest);
	WinHttpCloseHandle(hConnect);
	WinHttpCloseHandle(hSession);

	return response;
}

bool ListenEvents(int port, const std::string &token, const std::string &filterChat) {
	HINTERNET hSession = WinHttpOpen(
		L"WickedGram-Agent-CLI/2.0",
		WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
		WINHTTP_NO_PROXY_NAME,
		WINHTTP_NO_PROXY_BYPASS,
		0);
	if (!hSession) {
		std::cerr << "{\"status\":\"error\",\"error\":\"WinHttpOpen failed\"}" << std::endl;
		return false;
	}

	HINTERNET hConnect = WinHttpConnect(hSession, L"127.0.0.1", port, 0);
	if (!hConnect) {
		WinHttpCloseHandle(hSession);
		std::cerr << "{\"status\":\"error\",\"error\":\"Failed to connect to 127.0.0.1:" << port << "\"}" << std::endl;
		return false;
	}

	HINTERNET hRequest = WinHttpOpenRequest(
		hConnect,
		L"GET",
		L"/api/events",
		nullptr,
		WINHTTP_NO_REFERER,
		WINHTTP_DEFAULT_ACCEPT_TYPES,
		0);

	std::wstring headers = L"Accept: text/event-stream\r\n";
	if (!token.empty()) {
		headers += L"Authorization: Bearer " + ToWString(token) + L"\r\n";
	}
	if (!WinHttpSendRequest(hRequest, headers.c_str(), DWORD(headers.size()), nullptr, 0, 0, 0)
		|| !WinHttpReceiveResponse(hRequest, nullptr)) {
		std::cerr << "{\"status\":\"error\",\"error\":\"Failed to start SSE event listener\"}" << std::endl;
		WinHttpCloseHandle(hRequest);
		WinHttpCloseHandle(hConnect);
		WinHttpCloseHandle(hSession);
		return false;
	}

	DWORD statusCode = 0;
	DWORD size = sizeof(statusCode);
	WinHttpQueryHeaders(
		hRequest,
		WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
		WINHTTP_HEADER_NAME_BY_INDEX,
		&statusCode,
		&size,
		WINHTTP_NO_HEADER_INDEX);
	if (statusCode != 200) {
		std::string errBody;
		DWORD bytesAvail = 0;
		while (WinHttpQueryDataAvailable(hRequest, &bytesAvail) && bytesAvail > 0) {
			std::vector<char> buf(bytesAvail);
			DWORD bytesRead = 0;
			if (WinHttpReadData(hRequest, buf.data(), bytesAvail, &bytesRead) && bytesRead > 0) {
				errBody.append(buf.data(), bytesRead);
			}
		}
		if (!errBody.empty()) {
			std::cerr << errBody << std::endl;
		} else {
			std::cerr << "{\"status\":\"error\",\"http_status\":" << statusCode << "}" << std::endl;
		}
		WinHttpCloseHandle(hRequest);
		WinHttpCloseHandle(hConnect);
		WinHttpCloseHandle(hSession);
		return false;
	}

	std::cout << "[*] Listening for real-time events on 127.0.0.1:" << port << " (Press Ctrl+C to stop)..." << std::endl;

	std::string lineBuf;
	DWORD bytesAvailable = 0;
	while (WinHttpQueryDataAvailable(hRequest, &bytesAvailable) && bytesAvailable > 0) {
		std::vector<char> buffer(bytesAvailable);
		DWORD bytesRead = 0;
		if (WinHttpReadData(hRequest, buffer.data(), bytesAvailable, &bytesRead) && bytesRead > 0) {
			for (DWORD i = 0; i < bytesRead; ++i) {
				char c = buffer[i];
				if (c == '\n') {
					if (!lineBuf.empty() && lineBuf.back() == '\r') {
						lineBuf.pop_back();
					}
					if (!lineBuf.empty()) {
						if (!filterChat.empty()) {
							if (lineBuf.find("\"chat_id\":\"" + filterChat + "\"") != std::string::npos
								|| lineBuf.find("\"chat_id\":" + filterChat) != std::string::npos) {
								std::cout << lineBuf << std::endl;
							}
						} else {
							std::cout << lineBuf << std::endl;
						}
					}
					lineBuf.clear();
				} else {
					lineBuf += c;
				}
			}
		}
	}

	WinHttpCloseHandle(hRequest);
	WinHttpCloseHandle(hConnect);
	WinHttpCloseHandle(hSession);
	return true;
}

int ExecuteV2Operation(
		int port,
		const std::string &token,
		const std::string &path,
		const std::string &bodyJson,
		int waitSeconds) {
	const auto initial = HttpRequest("POST", path, port, token, bodyJson);
	if (!initial.error.empty()) {
		std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(initial.error) << "\"}" << std::endl;
		return 1;
	}
	if (initial.statusCode >= 400) {
		if (!initial.body.empty()) {
			std::cerr << initial.body << std::endl;
		} else {
			std::cerr << "{\"status\":\"error\",\"http_status\":" << initial.statusCode << "}" << std::endl;
		}
		return 1;
	}
	if (initial.statusCode != 202 || waitSeconds <= 0) {
		std::cout << initial.body << std::endl;
		return 0;
	}

	const auto opId = ExtractJsonStringField(initial.body, "operation_id");
	if (opId.empty()) {
		std::cout << initial.body << std::endl;
		return 0;
	}

	auto current = initial;
	const auto deadline = GetTickCount64() + static_cast<ULONGLONG>(waitSeconds) * 1000ULL;
	DWORD delayMs = 50;
	while (true) {
		const auto state = ExtractJsonStringField(current.body, "state");
		if (state == "succeeded") {
			std::cout << current.body << std::endl;
			return 0;
		}
		if (state == "failed" || state == "cancelled") {
			std::cout << current.body << std::endl;
			return 1;
		}
		const auto now = GetTickCount64();
		if (now >= deadline) {
			std::cout << current.body << std::endl;
			return 0;
		}
		const auto remaining = static_cast<DWORD>(deadline - now);
		Sleep((std::min)(delayMs, remaining));
		delayMs = (std::min)(DWORD(delayMs * 2), DWORD(250));

		current = HttpRequest("GET", "/api/v2/operations/" + UrlEncode(opId), port, token);
		if (!current.error.empty()) {
			std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(current.error) << "\"}" << std::endl;
			return 1;
		}
		if (current.statusCode >= 400) {
			std::cerr << current.body << std::endl;
			return 1;
		}
	}
}

void PrintHelp() {
	std::cout << "WickedGram Native AI Agent CLI\n"
		<< "Zero-dependency native controller for WickedGram Desktop (v1 + v2)\n\n"
		<< "Usage: agent [options] <command> [arguments]\n\n"
		<< "Commands:\n"
		<< "  status                           Check bridge and user status\n"
		<< "  capabilities                     Query v2 profile capabilities and limits\n"
		<< "  chats list [--limit N] [--query Q]  List recent loaded chats\n"
		<< "  chats get <chat_id>              Get details of a chat\n"
		<< "  messages get <chat_id> [--limit N]  Read loaded cache messages from chat\n"
		<< "  messages send <chat_id> <text> [--reply-to ID]  Send text message or reply\n"
		<< "  messages read <chat_id>          Mark chat as read\n"
		<< "  history <chat_id> [--limit N] [--cursor C] [--wait S|--no-wait]  Fetch paginated cloud history (v2)\n"
		<< "  search <chat_id> <query> [--limit N] [--cursor C] [--wait S|--no-wait]  Search cloud messages (v2)\n"
		<< "  download <chat_id> <message_id> [--kind document|photo|video|audio|voice] [--wait S|--no-wait]  Stage media (v2)\n"
		<< "  send-file <chat_id> <path> [--kind document|photo|video|audio] [--caption TEXT] [--reply-to ID] [--client-request-id UUID] [--wait S|--no-wait]  Send allowed local file (v2)\n"
		<< "  ops get <operation_id>           Check v2 async operation status\n"
		<< "  ops cancel <operation_id>        Cancel a v2 async operation\n"
		<< "  typing <chat_id>                 Send typing status indicator\n"
		<< "  ui open <chat_id>                Focus and open chat in WickedGram window\n"
		<< "  regdate <user_id>                Calculate estimated account registration date\n"
		<< "  backup export                    Export settings to JSON backup\n"
		<< "  backup import [--file <path>]    Import settings from backup file\n"
		<< "  events listen [--filter-chat ID] Listen to real-time events stream (SSE)\n\n"
		<< "Options:\n"
		<< "  --config <path>                  Path to wickedgram_agent.local.json\n"
		<< "  --port <port>                    Override bridge port (default: auto)\n"
		<< "  --token <token>                  Override Bearer token (default: auto)\n"
		<< "  --json                           Output structured JSON (default: true)\n"
		<< "  -h, --help                       Show this help message\n";
}

} // namespace

int main(int argc, char *argv[]) {
	SetConsoleOutputCP(CP_UTF8);

	std::wstring configOverridePath;
	int portOverride = 0;
	std::string tokenOverride;

	std::vector<std::string> args;
	for (int i = 1; i < argc; ++i) {
		std::string arg = argv[i];
		if (arg == "--config" && i + 1 < argc) {
			configOverridePath = ToWString(argv[++i]);
		} else if (arg == "--port" && i + 1 < argc) {
			portOverride = std::atoi(argv[++i]);
		} else if (arg == "--token" && i + 1 < argc) {
			tokenOverride = argv[++i];
		} else if (arg == "--help" || arg == "-h") {
			PrintHelp();
			return 0;
		} else if (arg == "--json") {
			// json flag accepted
		} else {
			args.push_back(arg);
		}
	}

	Config config = DiscoverConfig(configOverridePath);
	if (portOverride > 0 && portOverride <= 65535) {
		config.port = portOverride;
	}
	if (!tokenOverride.empty()) {
		config.token = tokenOverride;
	}

	if (args.empty()) {
		PrintHelp();
		return 1;
	}

	const auto cmd = args[0];

	if (cmd == "status") {
		const auto res = HttpRequest("GET", "/api/status", config.port, config.token);
		if (!res.error.empty()) {
			std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
			return 1;
		}
		std::cout << res.body << std::endl;
		return (res.statusCode == 200) ? 0 : 1;
	} else if (cmd == "capabilities") {
		const auto res = HttpRequest("GET", "/api/v2/capabilities", config.port, config.token);
		if (!res.error.empty()) {
			std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
			return 1;
		}
		std::cout << res.body << std::endl;
		return (res.statusCode == 200) ? 0 : 1;
	} else if (cmd == "history") {
		if (args.size() < 2) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: history <chat_id> [--limit N] [--cursor C] [--wait S|--no-wait]\"}" << std::endl;
			return 1;
		}
		const auto chatId = args[1];
		int limit = 50;
		std::string cursor;
		int waitSeconds = 15;
		for (size_t i = 2; i < args.size(); ++i) {
			if (args[i] == "--limit" && i + 1 < args.size()) {
				limit = std::atoi(args[++i].c_str());
			} else if (args[i] == "--cursor" && i + 1 < args.size()) {
				cursor = args[++i];
			} else if (args[i] == "--wait" && i + 1 < args.size()) {
				waitSeconds = std::atoi(args[++i].c_str());
			} else if (args[i] == "--no-wait") {
				waitSeconds = 0;
			}
		}
		std::string body = "{\"chat_id\":\"" + EscapeJsonString(chatId)
			+ "\",\"limit\":" + std::to_string(limit);
		if (!cursor.empty()) {
			body += ",\"cursor\":\"" + EscapeJsonString(cursor) + "\"";
		}
		body += "}";
		return ExecuteV2Operation(config.port, config.token, "/api/v2/history", body, waitSeconds);
	} else if (cmd == "search") {
		if (args.size() < 3) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: search <chat_id> <query> [--limit N] [--cursor C] [--wait S|--no-wait]\"}" << std::endl;
			return 1;
		}
		const auto chatId = args[1];
		const auto query = args[2];
		int limit = 50;
		std::string cursor;
		int waitSeconds = 15;
		for (size_t i = 3; i < args.size(); ++i) {
			if (args[i] == "--limit" && i + 1 < args.size()) {
				limit = std::atoi(args[++i].c_str());
			} else if (args[i] == "--cursor" && i + 1 < args.size()) {
				cursor = args[++i];
			} else if (args[i] == "--wait" && i + 1 < args.size()) {
				waitSeconds = std::atoi(args[++i].c_str());
			} else if (args[i] == "--no-wait") {
				waitSeconds = 0;
			}
		}
		std::string body = "{\"chat_id\":\"" + EscapeJsonString(chatId)
			+ "\",\"query\":\"" + EscapeJsonString(query)
			+ "\",\"limit\":" + std::to_string(limit);
		if (!cursor.empty()) {
			body += ",\"cursor\":\"" + EscapeJsonString(cursor) + "\"";
		}
		body += "}";
		return ExecuteV2Operation(config.port, config.token, "/api/v2/search", body, waitSeconds);
	} else if (cmd == "download") {
		if (args.size() < 3) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: download <chat_id> <message_id> [--kind document|photo|video|audio|voice] [--wait S|--no-wait]\"}" << std::endl;
			return 1;
		}
		const auto chatId = args[1];
		const auto messageId = std::atoll(args[2].c_str());
		std::string mediaKind = "document";
		int waitSeconds = 30;
		for (size_t i = 3; i < args.size(); ++i) {
			if (args[i] == "--kind" && i + 1 < args.size()) {
				mediaKind = args[++i];
			} else if (args[i] == "--wait" && i + 1 < args.size()) {
				waitSeconds = std::atoi(args[++i].c_str());
			} else if (args[i] == "--no-wait") {
				waitSeconds = 0;
			}
		}
		const std::string body = "{\"chat_id\":\"" + EscapeJsonString(chatId)
			+ "\",\"message_id\":" + std::to_string(messageId)
			+ ",\"media_kind\":\"" + EscapeJsonString(mediaKind) + "\"}";
		return ExecuteV2Operation(config.port, config.token, "/api/v2/files/download", body, waitSeconds);
	} else if (cmd == "send-file") {
		if (args.size() < 3) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: send-file <chat_id> <path> [--kind document|photo|video|audio] [--caption TEXT] [--reply-to ID] [--client-request-id UUID] [--wait S|--no-wait]\"}" << std::endl;
			return 1;
		}
		const auto chatId = args[1];
		const auto sourcePath = args[2];
		std::string kind = "document";
		std::string caption;
		long long replyTo = 0;
		std::string clientRequestId;
		int waitSeconds = 30;
		for (size_t i = 3; i < args.size(); ++i) {
			if (args[i] == "--kind" && i + 1 < args.size()) {
				kind = args[++i];
			} else if (args[i] == "--caption" && i + 1 < args.size()) {
				caption = args[++i];
			} else if (args[i] == "--reply-to" && i + 1 < args.size()) {
				replyTo = std::atoll(args[++i].c_str());
			} else if (args[i] == "--client-request-id" && i + 1 < args.size()) {
				clientRequestId = args[++i];
			} else if (args[i] == "--wait" && i + 1 < args.size()) {
				waitSeconds = std::atoi(args[++i].c_str());
			} else if (args[i] == "--no-wait") {
				waitSeconds = 0;
			}
		}
		if (clientRequestId.empty()) {
			clientRequestId = GenerateUuid();
		}
		if (clientRequestId.empty()) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Failed to generate client_request_id UUID\"}" << std::endl;
			return 1;
		}
		std::string body = "{\"chat_id\":\"" + EscapeJsonString(chatId)
			+ "\",\"source_path\":\"" + EscapeJsonString(sourcePath)
			+ "\",\"kind\":\"" + EscapeJsonString(kind)
			+ "\",\"client_request_id\":\"" + EscapeJsonString(clientRequestId) + "\"";
		if (!caption.empty()) {
			body += ",\"caption\":\"" + EscapeJsonString(caption) + "\"";
		}
		if (replyTo > 0) {
			body += ",\"reply_to\":" + std::to_string(replyTo);
		}
		body += "}";
		return ExecuteV2Operation(config.port, config.token, "/api/v2/files/send", body, waitSeconds);
	} else if (cmd == "ops") {
		if (args.size() < 3) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: ops (get|cancel) <operation_id>\"}" << std::endl;
			return 1;
		}
		const auto sub = args[1];
		const auto opId = args[2];
		if (sub == "get") {
			const auto res = HttpRequest("GET", "/api/v2/operations/" + UrlEncode(opId), config.port, config.token);
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200) ? 0 : 1;
		} else if (sub == "cancel") {
			const auto res = HttpRequest("POST", "/api/v2/operations/" + UrlEncode(opId) + "/cancel", config.port, config.token, "{}");
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200 || res.statusCode == 202) ? 0 : 1;
		}
		std::cerr << "{\"status\":\"error\",\"error\":\"Unknown ops subcommand: " << EscapeJsonString(sub) << "\"}" << std::endl;
		return 1;
	} else if (cmd == "chats") {
		if (args.size() < 2) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Missing chats subcommand (list|get)\"}" << std::endl;
			return 1;
		}
		const auto sub = args[1];
		if (sub == "list") {
			int limit = 50;
			std::string query;
			for (size_t i = 2; i < args.size(); ++i) {
				if (args[i] == "--limit" && i + 1 < args.size()) {
					limit = std::atoi(args[++i].c_str());
				} else if (args[i] == "--query" && i + 1 < args.size()) {
					query = args[++i];
				}
			}
			std::string path = "/api/chats?limit=" + std::to_string(limit);
			if (!query.empty()) {
				path += "&query=" + UrlEncode(query);
			}
			const auto res = HttpRequest("GET", path, config.port, config.token);
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200) ? 0 : 1;
		} else if (sub == "get") {
			if (args.size() < 3) {
				std::cerr << "{\"status\":\"error\",\"error\":\"Usage: chats get <chat_id>\"}" << std::endl;
				return 1;
			}
			const auto res = HttpRequest("GET", "/api/chats/" + args[2], config.port, config.token);
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200) ? 0 : 1;
		}
	} else if (cmd == "messages") {
		if (args.size() < 2) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Missing messages subcommand (get|send|read)\"}" << std::endl;
			return 1;
		}
		const auto sub = args[1];
		if (sub == "get") {
			if (args.size() < 3) {
				std::cerr << "{\"status\":\"error\",\"error\":\"Usage: messages get <chat_id> [--limit N]\"}" << std::endl;
				return 1;
			}
			int limit = 30;
			if (args.size() >= 5 && args[3] == "--limit") {
				limit = std::atoi(args[4].c_str());
			}
			const auto res = HttpRequest("GET", "/api/chats/" + args[2] + "/messages?limit=" + std::to_string(limit), config.port, config.token);
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200) ? 0 : 1;
		} else if (sub == "send") {
			if (args.size() < 4) {
				std::cerr << "{\"status\":\"error\",\"error\":\"Usage: messages send <chat_id> <text> [--reply-to ID]\"}" << std::endl;
				return 1;
			}
			const auto chatId = args[2];
			const auto text = args[3];
			long long replyTo = 0;
			for (size_t i = 4; i < args.size(); ++i) {
				if (args[i] == "--reply-to" && i + 1 < args.size()) {
					replyTo = std::atoll(args[++i].c_str());
				}
			}
			std::string body = "{\"text\":\"" + EscapeJsonString(text) + "\"";
			if (replyTo != 0) {
				body += ",\"reply_to\":" + std::to_string(replyTo);
			}
			body += "}";

			const auto res = HttpRequest("POST", "/api/chats/" + chatId + "/messages", config.port, config.token, body);
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200) ? 0 : 1;
		} else if (sub == "read") {
			if (args.size() < 3) {
				std::cerr << "{\"status\":\"error\",\"error\":\"Usage: messages read <chat_id>\"}" << std::endl;
				return 1;
			}
			const auto res = HttpRequest("POST", "/api/chats/" + args[2] + "/read", config.port, config.token);
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200) ? 0 : 1;
		}
	} else if (cmd == "typing") {
		if (args.size() < 2) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: typing <chat_id>\"}" << std::endl;
			return 1;
		}
		const auto res = HttpRequest("POST", "/api/chats/" + args[1] + "/typing", config.port, config.token);
		if (!res.error.empty()) {
			std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
			return 1;
		}
		std::cout << res.body << std::endl;
		return (res.statusCode == 200) ? 0 : 1;
	} else if (cmd == "ui") {
		if (args.size() < 3 || args[1] != "open") {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: ui open <chat_id>\"}" << std::endl;
			return 1;
		}
		const std::string body = "{\"chat_id\":\"" + EscapeJsonString(args[2]) + "\"}";
		const auto res = HttpRequest("POST", "/api/ui/open_chat", config.port, config.token, body);
		if (!res.error.empty()) {
			std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
			return 1;
		}
		std::cout << res.body << std::endl;
		return (res.statusCode == 200) ? 0 : 1;
	} else if (cmd == "regdate") {
		if (args.size() < 2) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: regdate <user_id>\"}" << std::endl;
			return 1;
		}
		const auto res = HttpRequest("GET", "/api/user/regdate?user_id=" + args[1], config.port, config.token);
		if (!res.error.empty()) {
			std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
			return 1;
		}
		std::cout << res.body << std::endl;
		return (res.statusCode == 200) ? 0 : 1;
	} else if (cmd == "backup") {
		if (args.size() < 2) {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: backup (export|import)\"}" << std::endl;
			return 1;
		}
		const auto sub = args[1];
		if (sub == "export") {
			const auto res = HttpRequest("POST", "/api/settings/backup/export", config.port, config.token);
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200) ? 0 : 1;
		} else if (sub == "import") {
			std::string filePath;
			if (args.size() >= 4 && args[2] == "--file") {
				filePath = args[3];
			}
			std::string body = "{}";
			if (!filePath.empty()) {
				body = "{\"file_path\":\"" + EscapeJsonString(filePath) + "\"}";
			}
			const auto res = HttpRequest("POST", "/api/settings/backup/import", config.port, config.token, body);
			if (!res.error.empty()) {
				std::cerr << "{\"status\":\"error\",\"error\":\"" << EscapeJsonString(res.error) << "\"}" << std::endl;
				return 1;
			}
			std::cout << res.body << std::endl;
			return (res.statusCode == 200) ? 0 : 1;
		}
	} else if (cmd == "events") {
		if (args.size() < 2 || args[1] != "listen") {
			std::cerr << "{\"status\":\"error\",\"error\":\"Usage: events listen [--filter-chat ID]\"}" << std::endl;
			return 1;
		}
		std::string filterChat;
		if (args.size() >= 4 && args[2] == "--filter-chat") {
			filterChat = args[3];
		}
		return ListenEvents(config.port, config.token, filterChat) ? 0 : 1;
	} else {
		std::cerr << "{\"status\":\"error\",\"error\":\"Unknown command: " << cmd << "\"}" << std::endl;
		return 1;
	}

	return 0;
}
