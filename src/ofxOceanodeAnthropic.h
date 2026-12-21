#pragma once

// Direct Anthropic Messages API transport, streamed (server-sent events), for
// assistants that run a tool loop (the timeline's composition assistant).
// Shares ofxOceanodeRequesty's transport: curl driven by a private (0600)
// config file, so the key and the body never appear in a process list. It
// differs in two ways the Requesty request cannot offer: the response is
// read event by event as it arrives, and the request can be stopped (the curl
// process is killed).
//
// streamMessages() blocks: call it from a worker thread. The callback runs on
// that thread, once per event, with the event's name and its parsed data.

#include "ofxOceanodeRequesty.h"
#include <atomic>
#include <csignal>
#include <fcntl.h>
#include <functional>
#include <spawn.h>
#include <sys/wait.h>

extern char** environ;

namespace ofxOceanodeAnthropic {
using Json = nlohmann::json;

constexpr const char* kMessagesUrl = "https://api.anthropic.com/v1/messages";
constexpr const char* kApiVersion = "2026-10-21";

// A key file: the bare key (what the Console gives), or "api_key: <key>".
// Empty when the file is missing or holds anything else.
inline std::string readKey(const std::string& path) {
	std::ifstream file(path);
	if(!file) return "";
	std::stringstream buffer;
	buffer << file.rdbuf();
	const std::string text = ofxOceanodeRequesty::trim(buffer.str());
	if(text.rfind("api_key:", 0) == 0) {
		std::istringstream config(text);
		return ofxOceanodeRequesty::parseKey(config);
	}
	if(text.empty() || text.find_first_of(" \t\r\n\"'") != std::string::npos) return "";
	return text;
}

struct StreamResult {
	int httpStatus = 0;
	bool cancelled = false;
	// A non-2xx response's message, a transport failure, or an `error` event.
	std::string error;
};

// One streamed request. `pid` holds the running curl's process id (0 when
// none) so another thread can stop it with cancel().
struct Request {
	std::atomic<int> pid { 0 };
	std::atomic<bool> cancelled { false };
	void cancel() {
		cancelled.store(true);
		const int running = pid.load();
		if(running > 0) ::kill(running, SIGTERM);
	}
};

inline std::string errorMessage(const std::string& body, int status) {
	const auto object = Json::parse(body, nullptr, false);
	std::string message = "Anthropic API HTTP " + std::to_string(status);
	if(object.is_object() && object.contains("error") && object["error"].is_object()) {
		const auto& error = object["error"];
		if(error.contains("type") && error["type"].is_string()) message += " (" + error["type"].get<std::string>() + ")";
		if(error.contains("message") && error["message"].is_string()) message += ": " + error["message"].get<std::string>();
	} else if(!body.empty()) {
		message += ": " + body.substr(0, 300);
	}
	return message;
}

// POSTs `body` (with "stream": true) and calls onEvent for each event until
// the stream ends, fails or is cancelled. `betas`: anthropic-beta values.
inline StreamResult streamMessages(const std::string& apiKey, const Json& body, const std::vector<std::string>& betas,
                                   Request& request, const std::function<void(const std::string& event, const Json& data)>& onEvent) {
	StreamResult result;
	if(apiKey.empty()) { result.error = "No Anthropic API key."; return result; }
	std::string tempDir = std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp/";
	if(!tempDir.empty() && tempDir.back() != '/') tempDir += '/';
	std::string pattern = tempDir + "oceanode_anthropic_XXXXXX";
	std::vector<char> filename(pattern.begin(), pattern.end());
	filename.push_back('\0');
	const int fd = mkstemp(filename.data());
	if(fd < 0) { result.error = "Cannot create the temporary request."; return result; }
	struct TempFile {
		std::string path;
		~TempFile() { std::remove(path.c_str()); }
	} temp { filename.data() };
	{
		FILE* file = fdopen(fd, "w");
		if(!file) { close(fd); result.error = "Cannot write the temporary request."; return result; }
		using ofxOceanodeRequesty::configQuote;
		std::string config = "url = " + configQuote(kMessagesUrl) + '\n';
		config += "request = \"POST\"\n";
		config += "header = " + configQuote("x-api-key: " + apiKey) + '\n';
		config += "header = \"content-type: application/json\"\n";
		config += "header = " + configQuote(std::string("anthropic-version: ") + kApiVersion) + '\n';
		if(!betas.empty()) {
			std::string joined;
			for(const auto& beta : betas) joined += (joined.empty() ? "" : ",") + beta;
			config += "header = " + configQuote("anthropic-beta: " + joined) + '\n';
		}
		config += "data = " + configQuote(body.dump()) + '\n';
		const bool written = fwrite(config.data(), 1, config.size(), file) == config.size();
		if(fclose(file) != 0 || !written) { result.error = "Cannot write the temporary request."; return result; }
	}

	int out[2];
	if(pipe(out) != 0) { result.error = "Cannot start curl."; return result; }
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
	posix_spawn_file_actions_addclose(&actions, out[0]);
	posix_spawn_file_actions_addclose(&actions, out[1]);
	posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	std::vector<std::string> args = {"curl", "--disable", "-sS", "-N", "--connect-timeout", "15", "--max-time", "900",
	                                 "--config", temp.path, "--write-out", "\n__OCEANODE_HTTP__%{http_code}\n"};
	std::vector<char*> argv;
	for(auto& arg : args) argv.push_back(arg.data());
	argv.push_back(nullptr);
	pid_t pid = 0;
	const int spawned = request.cancelled.load() ? -1 : posix_spawnp(&pid, "curl", &actions, nullptr, argv.data(), environ);
	posix_spawn_file_actions_destroy(&actions);
	close(out[1]);
	if(spawned != 0) {
		close(out[0]);
		result.cancelled = request.cancelled.load();
		if(!result.cancelled) result.error = "Could not start curl.";
		return result;
	}
	request.pid.store(pid);
	if(request.cancelled.load()) ::kill(pid, SIGTERM);   // (stopped while it started)

	// Server-sent events: "event: name", "data: {...}", a blank line ends one.
	// A non-2xx response is a plain JSON body instead; it is kept whole.
	FILE* stream = fdopen(out[0], "r");
	std::string line, eventName, data, raw;
	bool sawEvent = false;
	char chunk[8192];
	auto dispatch = [&]() {
		if(data.empty()) { eventName.clear(); return; }
		const auto parsed = Json::parse(data, nullptr, false);
		if(!parsed.is_discarded()) {
			const std::string name = eventName.empty() ? parsed.value("type", "") : eventName;
			if(name == "error") {
				const auto& error = parsed.contains("error") ? parsed["error"] : parsed;
				result.error = "Stream error: " + error.value("type", std::string("error")) + ": " + error.value("message", std::string());
			}
			if(onEvent) onEvent(name, parsed);
		}
		eventName.clear();
		data.clear();
	};
	while(stream != nullptr && fgets(chunk, sizeof(chunk), stream)) {
		line += chunk;
		if(line.empty() || line.back() != '\n') continue;   // a longer line: keep reading
		std::string text = line;
		line.clear();
		while(!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
		if(text.rfind("__OCEANODE_HTTP__", 0) == 0) { result.httpStatus = std::atoi(text.c_str() + 17); continue; }
		if(text.rfind("event:", 0) == 0) { sawEvent = true; eventName = ofxOceanodeRequesty::trim(text.substr(6)); continue; }
		if(text.rfind("data:", 0) == 0) {
			sawEvent = true;
			data += (data.empty() ? "" : "\n") + ofxOceanodeRequesty::trim(text.substr(5));
			continue;
		}
		if(text.empty()) { dispatch(); continue; }
		if(!sawEvent && raw.size() < 1024 * 1024) raw += text + "\n";
	}
	dispatch();
	if(stream != nullptr) fclose(stream); else close(out[0]);
	int status = 0;
	waitpid(pid, &status, 0);
	request.pid.store(0);
	result.cancelled = request.cancelled.load();
	if(result.cancelled) return result;
	if(result.httpStatus != 0 && (result.httpStatus < 200 || result.httpStatus >= 300)) {
		result.error = errorMessage(raw, result.httpStatus);
	} else if(result.httpStatus == 0 && result.error.empty()) {
		result.error = "The request failed or timed out. Check your connection.";
	}
	return result;
}
}
