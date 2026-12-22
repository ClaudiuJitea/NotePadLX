// Discord Rich Presence 2.1.711.1 (https://github.com/Zukaritasu/notepadpp_rpc), ported to NotePadLX (Linux).
// Copyright (C) 2025 - 2026 Zukaritasu. GPL v3 (see LICENSE).
// Shows in the local Discord client the file being edited (Discord's IPC: framed JSON SET_ACTIVITY commands).
// Rewrite of upstream's PluginDefinition/PluginDiscord/DiscordRichPresence/TextEditorInfo/LanguageInfo/FileFilter/
// PluginConfig/PluginDlgOption on the kit, Qt and POSIX; settings in <plugins config>/DiscordRPC.yaml (same keys).
// NPLX: Discord's IPC is the Unix socket discord-ipc-0..9 in $XDG_RUNTIME_DIR (also its app/com.discordapp.Discord
// and snap.discord folders for Flatpak/Snap), $TMPDIR, $TMP, $TEMP or /tmp (upstream: the named pipe
// \\.\pipe\discord-ipc-N); $NPLX_DISCORD_IPC_DIR names the only folder searched (tests). Nothing leaves the machine
// from the plugin itself: it talks to the local Discord client only.
// NPLX: no yaml-cpp: DiscordRPC.yaml is read and written by a small flat YAML reader/writer (key: value scalars,
// quoted like yaml-cpp's emitter; yaml-cpp's bool spellings and number checks); an unreadable file is reported and the
// defaults are used (upstream: an exception out of setInfo).
// NPLX: "Notepad++" in the texts shown in Discord and the plugin's messages is "NotePadLX" (the default Discord
// application is upstream's, so Discord itself still names it as upstream's application).
// NPLX: the workspace is the last folder name of the path on '/' too (upstream looked for '\\' only); a .gitignore
// pattern that is not a valid regular expression matches nothing (upstream: an exception in a noexcept function).
// NPLX: errors of the worker threads are shown with nplx::post (upstream: at the next notification).

#include "NplxPluginKit.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QCheckBox>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"

namespace
{
	using nplx::host;
	namespace fs = std::filesystem;

	// PluginResources.h
	constexpr const char* PLUGIN_VERSION_STR = "2.1.711.1";
	constexpr const char* TITLE_MBOX_DRPC = "Discord Rich Presence";
	constexpr const char* PLUGIN_CONFIG_FILENAME = "DiscordRPC.yaml";
	constexpr const char* DEF_DETAILS_FORMAT = "Editing: %(file)";
	constexpr const char* DEF_STATE_FORMAT = "Size: %(size)";
	constexpr const char* DEF_LARGE_TEXT_FORMAT = "Editing a %(LANG) file";
	constexpr const char* DEF_APPLICATION_ID_STR = "938157386068279366";
	constexpr int64_t DEF_APPLICATION_ID = 938157386068279366LL;
	constexpr int RPC_UPDATE_TIME = 15000;
	constexpr int RPC_TIME_RECONNECTION = 2000;
	constexpr unsigned DEF_REFRESH_TIME = 1000;
	constexpr int DEF_IDLE_TIME = 300; // seconds
	constexpr int64_t MIN_CLIENT_ID = 10000000000000000LL; // 1E16
	constexpr int MIN_LENGTH_CLIENT_ID = 17;
	constexpr size_t MAX_FORMAT_BUF = 128;
	constexpr int THREAD_UPDATE_INTERVAL_MS = 1000;
	constexpr const char* NPP_NAME = "NotePadLX";
	constexpr const char* NPP_DEFAULTIMAGE = "favicon";
	constexpr const char* NPP_IDLEIMAGE = "idle";

	const char* const aboutText = "Shows in Discord the file that is currently being edited in NotePadLX.\nLicense GPLv3.";

	int64_t nowSeconds()
	{
		return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	}

	void showError(const std::string& message) { nplx::messageBox(TITLE_MBOX_DRPC, message, true); }

	// worker errors, shown on the GUI thread
	void queueErrorMessage(const std::string& message)
	{
		nplx::post([message] {
			QMessageBox::critical(static_cast<QWidget*>(host().data()._nppHandle), QStringLiteral("Discord Rich Presence Error"),
				QString::fromStdString(message));
		});
	}

	// ---- DiscordRPC.yaml (flat mappings of scalars) ----

	namespace yaml
	{
		std::string trim(const std::string& s)
		{
			const size_t a = s.find_first_not_of(" \t\r");
			if (a == std::string::npos)
				return {};
			const size_t b = s.find_last_not_of(" \t\r");
			return s.substr(a, b - a + 1);
		}

		void appendUtf8(std::string& out, uint32_t cp)
		{
			if (cp < 0x80)
				out += char(cp);
			else if (cp < 0x800)
			{
				out += char(0xC0 | (cp >> 6));
				out += char(0x80 | (cp & 0x3F));
			}
			else if (cp < 0x10000)
			{
				out += char(0xE0 | (cp >> 12));
				out += char(0x80 | ((cp >> 6) & 0x3F));
				out += char(0x80 | (cp & 0x3F));
			}
			else
			{
				out += char(0xF0 | (cp >> 18));
				out += char(0x80 | ((cp >> 12) & 0x3F));
				out += char(0x80 | ((cp >> 6) & 0x3F));
				out += char(0x80 | (cp & 0x3F));
			}
		}

		// a scalar after "key:" (quoted or plain, without its comment)
		std::string scalar(const std::string& raw)
		{
			const std::string s = trim(raw);
			if (s.empty())
				return {};
			std::string out;
			if (s[0] == '"')
			{
				for (size_t i = 1; i < s.size(); i++)
				{
					const char c = s[i];
					if (c == '"')
						break;
					if (c != '\\' || i + 1 >= s.size())
					{
						out += c;
						continue;
					}
					const char e = s[++i];
					switch (e)
					{
						case 'n': out += '\n'; break;
						case 't': out += '\t'; break;
						case 'r': out += '\r'; break;
						case '0': out += '\0'; break;
						case 'x':
						case 'u':
						case 'U':
						{
							const size_t len = e == 'x' ? 2 : e == 'u' ? 4 : 8;
							uint32_t cp = 0;
							if (i + len < s.size())
							{
								std::from_chars(s.data() + i + 1, s.data() + i + 1 + len, cp, 16);
								i += len;
							}
							appendUtf8(out, cp);
							break;
						}
						default: out += e; break;
					}
				}
				return out;
			}
			if (s[0] == '\'')
			{
				for (size_t i = 1; i < s.size(); i++)
				{
					if (s[i] == '\'')
					{
						if (i + 1 < s.size() && s[i + 1] == '\'')
						{
							out += '\'';
							i++;
							continue;
						}
						break;
					}
					out += s[i];
				}
				return out;
			}
			const size_t comment = s.find(" #");
			return trim(comment == std::string::npos ? s : s.substr(0, comment));
		}

		std::map<std::string, std::string> read(std::istream& in)
		{
			std::map<std::string, std::string> values;
			std::string line;
			while (std::getline(in, line))
			{
				const std::string t = trim(line);
				if (t.empty() || t[0] == '#' || t == "---" || t == "...")
					continue;
				size_t colon = std::string::npos;
				char quote = 0;
				for (size_t i = 0; i < line.size(); i++)
				{
					const char c = line[i];
					if (quote)
					{
						if (c == quote)
							quote = 0;
						continue;
					}
					if ((c == '"' || c == '\'') && trim(line.substr(0, i)).empty())
						quote = c;
					else if (c == ':' && (i + 1 == line.size() || line[i + 1] == ' ' || line[i + 1] == '\t'))
					{
						colon = i;
						break;
					}
				}
				if (colon == std::string::npos)
					throw std::runtime_error("invalid line: " + t);
				values[scalar(line.substr(0, colon))] = scalar(line.substr(colon + 1));
			}
			return values;
		}

		// yaml-cpp's as<bool>
		bool toBool(const std::map<std::string, std::string>& v, const char* key, bool def)
		{
			auto it = v.find(key);
			if (it == v.end())
				return def;
			static const char* const yes[] = { "y", "Y", "yes", "Yes", "YES", "true", "True", "TRUE", "on", "On", "ON" };
			static const char* const no[] = { "n", "N", "no", "No", "NO", "false", "False", "FALSE", "off", "Off", "OFF" };
			for (const char* y : yes)
				if (it->second == y)
					return true;
			for (const char* n : no)
				if (it->second == n)
					return false;
			return def;
		}

		template<typename T>
		T toNumber(const std::map<std::string, std::string>& v, const char* key, T def)
		{
			auto it = v.find(key);
			if (it == v.end())
				return def;
			const std::string& s = it->second;
			T value {};
			auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value, 10);
			if (ec != std::errc() || end != s.data() + s.size() || s.empty())
				return def;
			return value;
		}

		std::string toString(const std::map<std::string, std::string>& v, const char* key, const char* def)
		{
			auto it = v.find(key);
			return it == v.end() ? std::string(def) : it->second;
		}

		// a string as yaml-cpp's emitter writes it: plain when it can, else double-quoted
		std::string quote(const std::string& s)
		{
			bool plain = !s.empty() && s.front() != ' ' && s.back() != ' ' && std::string("-?:,[]{}#&*!|>'\"%@`").find(s.front()) == std::string::npos
				&& s.find(": ") == std::string::npos && s.find(" #") == std::string::npos && s.back() != ':';
			static const char* const special[] = { "y", "Y", "yes", "Yes", "YES", "true", "True", "TRUE", "on", "On", "ON", "n", "N", "no", "No",
				"NO", "false", "False", "FALSE", "off", "Off", "OFF", "null", "Null", "NULL", "~" };
			for (const char* w : special)
				if (s == w)
					plain = false;
			if (plain)
			{
				double d = 0;
				auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), d);
				if (ec == std::errc() && end == s.data() + s.size())
					plain = false;
			}
			for (const unsigned char c : s)
				if (c < 0x20)
					plain = false;
			if (plain)
				return s;
			std::string out = "\"";
			for (const unsigned char c : s)
			{
				if (c == '"' || c == '\\')
				{
					out += '\\';
					out += char(c);
				}
				else if (c == '\n')
					out += "\\n";
				else if (c == '\t')
					out += "\\t";
				else if (c < 0x20)
				{
					char buf[8];
					std::snprintf(buf, sizeof buf, "\\x%02x", c);
					out += buf;
				}
				else
					out += char(c);
			}
			return out + "\"";
		}
	}

	// ---- PluginConfig ----

	struct PluginConfig
	{
		int64_t clientId = DEF_APPLICATION_ID;
		unsigned refreshTime = DEF_REFRESH_TIME;
		std::string detailsFormat = DEF_DETAILS_FORMAT;
		std::string stateFormat = DEF_STATE_FORMAT;
		std::string largeTextFormat = DEF_LARGE_TEXT_FORMAT;
		bool enable = true;
		bool hideState = false;
		bool langImage = true;
		bool elapsedTime = true;
		bool hideDetails = false;
		bool buttonRepository = false;
		bool hideIfPrivate = false;
		bool hideIdleStatus = false;
		int idleTime = DEF_IDLE_TIME;

		bool operator==(const PluginConfig&) const = default;
	};

	std::string truncateFormat(std::string s)
	{
		if (s.size() > MAX_FORMAT_BUF - 1)
			s.resize(MAX_FORMAT_BUF - 1);
		return s;
	}

	class ConfigManager
	{
	public:
		PluginConfig get()
		{
			std::lock_guard<std::mutex> lock(_mutex);
			return _config;
		}

		bool set(const PluginConfig& config, bool save)
		{
			{
				std::lock_guard<std::mutex> lock(_mutex);
				_config = config;
			}
			return save ? this->save() : true;
		}

		static std::string path() { return host().pluginsConfigDir() + "/" + PLUGIN_CONFIG_FILENAME; }

		void load()
		{
			std::lock_guard<std::mutex> lock(_mutex);
			_config = PluginConfig();
			std::error_code ec;
			if (!fs::exists(path(), ec))
				return;
			std::ifstream stream(path());
			if (!stream.is_open())
				throw std::runtime_error(std::string("The file does not exist or could not be opened: ") + PLUGIN_CONFIG_FILENAME);
			std::map<std::string, std::string> v;
			try
			{
				v = yaml::read(stream);
			}
			catch (const std::exception&)
			{
				throw std::runtime_error(std::string("The configuration file format is invalid: ") + PLUGIN_CONFIG_FILENAME);
			}
			_config.hideDetails = yaml::toBool(v, "hideDetails", false);
			_config.elapsedTime = yaml::toBool(v, "elapsedTime", true);
			_config.enable = yaml::toBool(v, "enable", true);
			_config.langImage = yaml::toBool(v, "langImage", true);
			_config.hideState = yaml::toBool(v, "hideState", false);
			_config.clientId = yaml::toNumber<int64_t>(v, "clientId", DEF_APPLICATION_ID);
			_config.refreshTime = yaml::toNumber<unsigned>(v, "refreshTime", DEF_REFRESH_TIME);
			_config.buttonRepository = yaml::toBool(v, "buttonRepository", false);
			_config.hideIfPrivate = yaml::toBool(v, "hideIfPrivate", false);
			_config.hideIdleStatus = yaml::toBool(v, "hideIdleStatus", false);
			_config.idleTime = yaml::toNumber<int>(v, "idleTime", DEF_IDLE_TIME);
			if (_config.clientId < MIN_CLIENT_ID)
				_config.clientId = DEF_APPLICATION_ID;
			if (_config.refreshTime < static_cast<unsigned>(RPC_UPDATE_TIME))
				_config.refreshTime = DEF_REFRESH_TIME;
			_config.detailsFormat = truncateFormat(yaml::toString(v, "detailsFormat", DEF_DETAILS_FORMAT));
			_config.stateFormat = truncateFormat(yaml::toString(v, "stateFormat", DEF_STATE_FORMAT));
			_config.largeTextFormat = truncateFormat(yaml::toString(v, "largeTextFormat", DEF_LARGE_TEXT_FORMAT));
		}

		bool save()
		{
			const PluginConfig c = get();
			std::ostringstream out;
			auto b = [](bool v) { return v ? "true" : "false"; };
			out << "hideDetails: " << b(c.hideDetails) << "\n"
				<< "elapsedTime: " << b(c.elapsedTime) << "\n"
				<< "enable: " << b(c.enable) << "\n"
				<< "langImage: " << b(c.langImage) << "\n"
				<< "hideState: " << b(c.hideState) << "\n"
				<< "clientId: " << c.clientId << "\n"
				<< "detailsFormat: " << yaml::quote(c.detailsFormat) << "\n"
				<< "stateFormat: " << yaml::quote(c.stateFormat) << "\n"
				<< "largeTextFormat: " << yaml::quote(c.largeTextFormat) << "\n"
				<< "refreshTime: " << c.refreshTime << "\n"
				<< "buttonRepository: " << b(c.buttonRepository) << "\n"
				<< "hideIfPrivate: " << b(c.hideIfPrivate) << "\n"
				<< "hideIdleStatus: " << b(c.hideIdleStatus) << "\n"
				<< "idleTime: " << c.idleTime;
			std::error_code ec;
			fs::create_directories(fs::path(path()).parent_path(), ec);
			std::ofstream file(path(), std::ios::binary | std::ios::trunc);
			if (!file)
			{
				showError("Error writing to the configuration file. " + path());
				return false;
			}
			file << out.str();
			return static_cast<bool>(file);
		}

	private:
		PluginConfig _config;
		std::mutex _mutex;
	};

	ConfigManager& configManager()
	{
		static ConfigManager instance;
		return instance;
	}

	// ---- BasicThread ----

	class BasicThread
	{
	public:
		using Routine = std::function<void(BasicThread&)>;
		explicit BasicThread(Routine run) : _thread([this, run] { run(*this); }) {}
		~BasicThread()
		{
			stop();
			if (_thread.joinable())
				_thread.join();
		}
		void stop()
		{
			{
				std::lock_guard<std::mutex> lock(_mutex);
				_keepRunning = false;
			}
			_cv.notify_all();
		}
		bool keepRunning() const { return _keepRunning; }
		// false when stopped while sleeping
		bool sleep(int milliseconds)
		{
			std::unique_lock<std::mutex> lock(_mutex);
			_cv.wait_for(lock, std::chrono::milliseconds(milliseconds), [this] { return !_keepRunning.load(); });
			return _keepRunning;
		}

	private:
		std::atomic<bool> _keepRunning { true };
		std::mutex _mutex;
		std::condition_variable _cv;
		std::thread _thread; // last: started when the rest is ready
	};

	// ---- DiscordRichPresence (IPC) ----

	using ErrorCallback = std::function<void(const std::string&)>;

	struct Presence
	{
		std::string state, details, largeImage, largeText, smallImage, smallText, repositoryUrl;
		int64_t startTime = 0;
		int64_t endTime = 0;
		bool enableButtonRepository = false;
		bool operator==(const Presence&) const = default;
	};

	enum DiscordOpcode : uint32_t
	{
		OP_HANDSHAKE = 0,
		OP_FRAME = 1,
		OP_CLOSE = 2
	};

	struct DiscordIPCHeader
	{
		uint32_t opcode;
		uint32_t length;
	};

	std::vector<std::string> ipcFolders()
	{
		if (const char* dir = std::getenv("NPLX_DISCORD_IPC_DIR"); dir && *dir)
			return { dir };
		std::vector<std::string> folders;
		for (const char* var : { "XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP" })
			if (const char* dir = std::getenv(var); dir && *dir)
			{
				folders.push_back(dir);
				if (std::strcmp(var, "XDG_RUNTIME_DIR") == 0)
				{
					folders.push_back(std::string(dir) + "/app/com.discordapp.Discord");
					folders.push_back(std::string(dir) + "/snap.discord");
				}
			}
		folders.push_back("/tmp");
		return folders;
	}

	constexpr int PIPE_WRITE_TIMEOUT_MS = 2000;
	constexpr int PIPE_READ_TIMEOUT_MS = 3000;

	bool writeWithTimeout(int fd, const void* buffer, size_t size, int timeoutMs)
	{
		const char* p = static_cast<const char*>(buffer);
		while (size > 0)
		{
			pollfd pfd { fd, POLLOUT, 0 };
			if (::poll(&pfd, 1, timeoutMs) <= 0 || !(pfd.revents & POLLOUT))
				return false;
			const ssize_t n = ::send(fd, p, size, MSG_NOSIGNAL);
			if (n < 0)
			{
				if (errno == EINTR || errno == EAGAIN)
					continue;
				return false;
			}
			p += n;
			size -= static_cast<size_t>(n);
		}
		return true;
	}

	bool readWithTimeout(int fd, void* buffer, size_t size, int timeoutMs)
	{
		char* p = static_cast<char*>(buffer);
		while (size > 0)
		{
			pollfd pfd { fd, POLLIN, 0 };
			if (::poll(&pfd, 1, timeoutMs) <= 0 || !(pfd.revents & (POLLIN | POLLHUP)))
				return false;
			const ssize_t n = ::recv(fd, p, size, 0);
			if (n < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			if (n <= 0)
				return false;
			p += n;
			size -= static_cast<size_t>(n);
		}
		return true;
	}

	class DiscordRichPresence
	{
	public:
		static constexpr int MAX_PIPE_ATTEMPTS = 10;
		static constexpr size_t MIN_STRING_LENGTH = 2;

		DiscordRichPresence() { m_lastUpdateTime = nowSeconds(); }
		~DiscordRichPresence() { Close(); }

		void Update(ErrorCallback exc = nullptr)
		{
			std::lock_guard<std::recursive_mutex> lock(m_mutex);
			if (!m_connected || m_pipe < 0 || m_lastJsonSent.empty())
				return;
			if (!sendDiscordMessageSync(OP_FRAME, m_lastJsonSent, exc))
				m_connected = false;
		}

		bool Connect(int64_t clientId, ErrorCallback exc = nullptr)
		{
			std::lock_guard<std::recursive_mutex> lock(m_mutex);
			if (!m_connected)
				return m_connected = connectToDiscord(clientId, exc);
			return true;
		}

		void Close(ErrorCallback exc = nullptr)
		{
			std::lock_guard<std::recursive_mutex> lock(m_mutex);
			if (m_connected && m_pipe >= 0)
			{
				sendDiscordMessageSync(OP_CLOSE, "{}", exc);
				disconnect();
			}
		}

		bool SetPresence(const Presence& presence, bool isIdling, ErrorCallback exc = nullptr)
		{
			std::lock_guard<std::recursive_mutex> lock(m_mutex);
			if (!isIdling)
				m_lastUpdateTime = nowSeconds();
			if (m_presence == presence)
				return true; // no changes, skip update
			m_presence = presence;
			return UpdatePresence(presence, exc);
		}

		bool SetIdleStatus(const Presence* presence, ErrorCallback exc = nullptr)
		{
			std::lock_guard<std::recursive_mutex> lock(m_mutex);
			if (!m_connected || m_pipe < 0)
			{
				if (exc)
					exc("Not connected to Discord");
				return false;
			}
			m_lastJsonSent = presenceToJson(!presence ? m_presence : *presence);
			return sendDiscordMessageSync(OP_FRAME, m_lastJsonSent, exc);
		}

		bool IsConnected() const { return m_connected; }
		bool LastUpdateTimeElapsed(int64_t elapsed) const { return nowSeconds() - m_lastUpdateTime.load() >= elapsed; }

	private:
		bool UpdatePresence(const Presence& presence, ErrorCallback exc)
		{
			if (!m_connected || m_pipe < 0)
			{
				if (exc)
					exc("Not connected to Discord");
				return false;
			}
			m_lastJsonSent = presenceToJson(presence);
			return sendDiscordMessageSync(OP_FRAME, m_lastJsonSent, exc);
		}

		std::string presenceToJson(const Presence& presence) const
		{
			using json = nlohmann::json;
			json j;
			j["cmd"] = "SET_ACTIVITY";
			j["nonce"] = generateNonce();
			auto& args = j["args"];
			args["pid"] = static_cast<int64_t>(::getpid());
			auto& activity = args["activity"];
			if (presence.state.size() >= MIN_STRING_LENGTH)
				activity["state"] = presence.state;
			if (presence.details.size() >= MIN_STRING_LENGTH)
				activity["details"] = presence.details;
			if (presence.startTime > 0)
			{
				activity["timestamps"]["start"] = presence.startTime;
				if (presence.endTime > 0)
					activity["timestamps"]["end"] = presence.endTime;
			}
			json assets = json::object();
			if (!presence.largeImage.empty())
				assets["large_image"] = presence.largeImage;
			if (presence.largeText.size() >= MIN_STRING_LENGTH)
				assets["large_text"] = presence.largeText;
			if (!presence.smallImage.empty())
				assets["small_image"] = presence.smallImage;
			if (presence.smallText.size() >= MIN_STRING_LENGTH)
				assets["small_text"] = presence.smallText;
			if (!assets.empty())
				activity["assets"] = assets;
			if (presence.enableButtonRepository && !presence.repositoryUrl.empty())
				activity["buttons"] = json::array({ { { "label", "View Repository" }, { "url", presence.repositoryUrl } } });
			return j.dump(-1, ' ', false, json::error_handler_t::replace);
		}

		static std::string generateNonce()
		{
			static std::mt19937 gen(std::random_device {}());
			static std::uniform_int_distribution<> dis(100000, 999999);
			return std::to_string(dis(gen));
		}

		bool connectToDiscord(int64_t clientId, ErrorCallback exc)
		{
			disconnect();
			for (const std::string& folder : ipcFolders())
				for (int i = 0; i < MAX_PIPE_ATTEMPTS; i++)
				{
					const std::string pipeName = folder + "/discord-ipc-" + std::to_string(i);
					sockaddr_un addr {};
					if (pipeName.size() >= sizeof(addr.sun_path))
						continue;
					std::error_code ec;
					if (!fs::exists(pipeName, ec))
						continue;
					const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
					if (fd < 0)
						continue;
					addr.sun_family = AF_UNIX;
					std::memcpy(addr.sun_path, pipeName.c_str(), pipeName.size() + 1);
					if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
					{
						::close(fd);
						continue;
					}
					m_pipe = fd;
					const std::string handshake = R"({"v":1,"client_id":")" + std::to_string(clientId) + R"("})";
					if (sendDiscordMessageSync(OP_HANDSHAKE, handshake, exc))
						return true;
					disconnect();
				}
			if (exc)
				exc("Could not connect to Discord. Is Discord running?");
			return false;
		}

		bool sendDiscordMessageSync(uint32_t opcode, const std::string& json, ErrorCallback exc)
		{
			const DiscordIPCHeader header { opcode, static_cast<uint32_t>(json.size()) };
			if (!writeWithTimeout(m_pipe, &header, sizeof(header), PIPE_WRITE_TIMEOUT_MS))
				return opcode == OP_CLOSE; // closing: ignore write failures (Discord may have closed it)
			if (opcode == OP_CLOSE)
				return true; // no need to wait for a response when closing
			if (!writeWithTimeout(m_pipe, json.data(), json.size(), PIPE_WRITE_TIMEOUT_MS))
				return false;

			DiscordIPCHeader responseHeader {};
			if (!readWithTimeout(m_pipe, &responseHeader, sizeof(responseHeader), PIPE_READ_TIMEOUT_MS))
			{
				if (exc)
					exc("Failed to read response header from pipe");
				disconnect();
				return false;
			}
			if (responseHeader.length > 0)
			{
				if (responseHeader.length > (64u << 20))
				{
					disconnect();
					return false;
				}
				std::string response(responseHeader.length, '\0');
				if (!readWithTimeout(m_pipe, response.data(), responseHeader.length, PIPE_READ_TIMEOUT_MS))
				{
					if (exc)
						exc("Failed to read response body from pipe");
					return false;
				}
				try
				{
					const nlohmann::json j = nlohmann::json::parse(response);
					if (j.contains("evt") && j["evt"] == "ERROR")
					{
						const std::string errorCode = j.contains("code") ? j["code"].dump() : "Unknown";
						const std::string errorMessage = j.contains("message") ? j["message"].dump() : "Discord Error";
						if (exc)
							exc("Discord Error " + errorCode + ": " + errorMessage);
						return false;
					}
					return true;
				}
				catch (const nlohmann::json::parse_error& e)
				{
					if (exc)
						exc("Failed to parse Discord response: " + std::string(e.what()));
					return false;
				}
			}
			return true;
		}

		void disconnect()
		{
			if (m_pipe >= 0)
			{
				::close(m_pipe);
				m_pipe = -1;
			}
			m_connected = false;
		}

		std::recursive_mutex m_mutex;
		int m_pipe = -1;
		std::atomic<bool> m_connected { false };
		std::atomic<int64_t> m_lastUpdateTime { 0 };
		Presence m_presence;
		std::string m_lastJsonSent;
	};

	// ---- LanguageInfo ----

	struct LanguageInfo
	{
		std::string name;
		std::string largeImage;

		static LanguageInfo get(const std::string& extension)
		{
			if (extension.empty())
				return { "TEXT", NPP_DEFAULTIMAGE };
			int current = L_TEXT;
			host().npp(NPPM_GETCURRENTLANGTYPE, 0, reinterpret_cast<LPARAM>(&current));
			switch (current)
			{
				case L_JAVA: return { "JAVA", "java" };
				case L_JAVASCRIPT:
				case L_JS_EMBEDDED: return { "JAVASCRIPT", "javascript" };
				case L_C: return { "C", "c" };
				case L_CPP: return { "C++", "cpp" };
				case L_CS: return { "C#", "csharp" };
				case L_CSS: return { "CSS", "css" };
				case L_HASKELL: return { "HASKELL", "haskell" };
				case L_HTML: return { "HTML", "html" };
				case L_PHP: return { "PHP", "php" };
				case L_PYTHON: return { "PYTHON", "python" };
				case L_RUBY: return { "RUBY", "ruby" };
				case L_XML: return { "XML", "xml" };
				case L_VB: return { "VISUALBASIC", "visualbasic" };
				case L_BASH:
				case L_BATCH: return { "BATCH", "cmd" };
				case L_LUA: return { "LUA", "lua" };
				case L_CMAKE: return { "CMAKE", "cmake" };
				case L_PERL: return { "PERL", "perl" };
				case L_JSON: return { "JSON", "json" };
				case L_YAML: return { "YAML", "yaml" };
				case L_OBJC: return { "OBJECTIVE-C", "objectivec" };
				case L_RUST: return { "RUST", "rust" };
				case L_LISP: return { "LISP", "lisp" };
				case L_R: return { "R", "r" };
				case L_SWIFT: return { "SWIFT", "swift" };
				case L_FORTRAN: return { "FORTRAN", "fortran" };
				case L_ERLANG: return { "ERLANG", "erlang" };
				case L_COFFEESCRIPT: return { "COFFEESCRIPT", "coffeescript" };
				case L_RC: return { "RESOURCE", NPP_DEFAULTIMAGE };
				case L_ASM: return { "ASSEMBLY", "assembly" };
				case L_SQL: return { "SQL", "sql" };
				case L_MATLAB: return { "MATLAB", "matlab" };
				case L_PROPS: return { "PROPERTIES", "properties" };
				default:
					if (extension == ".gitignore")
						return { "GIT", "git" };
					if (extension == ".md" || extension == ".markdown")
						return { "MARKDOWN", "markdown" };
					if (extension == ".ts" || extension == ".tsx")
						return { "TYPESCRIPT", "typescript" };
					break;
			}
			return { "TEXT", NPP_DEFAULTIMAGE };
		}
	};

	// ---- FileFilter (.gitignore patterns) ----

	class FileFilter
	{
	public:
		bool IsPrivate(const std::string& filePath) const
		{
			for (const auto& pattern : ignorePatterns)
				if (MatchesPattern(pattern, filePath))
					return true;
			return false;
		}

		void LoadGitignore(const std::string& gitignorePath)
		{
			std::error_code ec;
			if (gitignorePath.empty() || !fs::exists(gitignorePath, ec))
			{
				Clean();
				return;
			}
			ignorePatterns.clear();
			std::ifstream file(gitignorePath);
			if (!file.is_open())
			{
				Clean();
				return;
			}
			std::string line;
			while (std::getline(file, line))
			{
				line.erase(0, line.find_first_not_of(" \t\r"));
				line.erase(line.find_last_not_of(" \t\r") + 1);
				if (line.empty() || line[0] == '#')
					continue;
				ignorePatterns.push_back(line);
			}
			currentParent = fs::path(gitignorePath).parent_path().string();
		}

	private:
		bool MatchesPattern(const std::string& pattern, const std::string& filePath) const
		{
			std::error_code ec;
			fs::path relative = fs::relative(fs::path(filePath), fs::path(currentParent), ec);
			if (ec)
				relative = fs::path(filePath).filename();
			const std::string normalized = relative.generic_string();
			std::string rx = pattern;
			std::replace(rx.begin(), rx.end(), '\\', '/');
			if (!rx.empty() && rx[0] == '/')
				rx.erase(0, 1);
			try
			{
				rx = std::regex_replace(rx, std::regex(R"(\*\*)"), R"(.*)");
				rx = std::regex_replace(rx, std::regex(R"(\*)"), R"([^/]*)");
				rx = std::regex_replace(rx, std::regex(R"(\?)"), R"([^/])");
				return std::regex_search(normalized, std::regex(rx));
			}
			catch (const std::regex_error&)
			{
				return false;
			}
		}

		void Clean()
		{
			ignorePatterns.clear();
			currentParent.clear();
		}

		std::vector<std::string> ignorePatterns;
		std::string currentParent;
	};

	// ---- TextEditorInfo ----

	const char* const TOKENS[] = { "%(file)", "%(extension)", "%(line)", "%(column)", "%(size)", "%(line_count)", "%(lang)", "%(Lang)",
		"%(LANG)", "%(position)", "%(workspace)" };
	constexpr size_t TOKEN_COUNT = sizeof(TOKENS) / sizeof(TOKENS[0]);

	// StrFormatByteSize64A: three significant digits, truncated
	std::string formatByteSize(int64_t size)
	{
		if (size < 1024)
			return std::to_string(size) + " bytes";
		static const char* const units[] = { "KB", "MB", "GB", "TB", "PB", "EB" };
		double value = static_cast<double>(size);
		int unit = -1;
		while (value >= 1000 && unit < 5)
		{
			value /= 1024;
			unit++;
		}
		if (unit < 0)
		{
			value /= 1024;
			unit = 0;
		}
		char buf[32];
		if (value < 10)
			std::snprintf(buf, sizeof buf, "%.2f %s", std::floor(value * 100) / 100, units[unit]);
		else if (value < 100)
			std::snprintf(buf, sizeof buf, "%.1f %s", std::floor(value * 10) / 10, units[unit]);
		else
			std::snprintf(buf, sizeof buf, "%.0f %s", std::floor(value), units[unit]);
		return buf;
	}

	std::string lastFolderName(const std::string& path)
	{
		const size_t slash = path.find_last_of("\\/");
		return slash == std::string::npos ? path : path.substr(slash + 1);
	}

	class TextEditorInfo
	{
	public:
		void LoadEditorStatus()
		{
			if (!host().currentView())
				return;
			const std::string full = host().currentPath();
			const fs::path p(full);
			_name = p.filename().string();
			_extension = p.extension().string();
			std::string lowerExtension = _extension;
			std::transform(lowerExtension.begin(), lowerExtension.end(), lowerExtension.begin(), [](unsigned char c) { return char(std::tolower(c)); });
			_langInfo = LanguageInfo::get(lowerExtension);

			// old values, to check if something changed for idle detection
			const std::string oldLine = props[2], oldColumn = props[3];
			const int64_t oldFileLength = _lastFileLength;

			props[0] = _name;
			props[1] = _extension;
			props[2] = std::to_string(host().npp(NPPM_GETCURRENTLINE) + 1);
			props[3] = std::to_string(host().npp(NPPM_GETCURRENTCOLUMN) + 1);
			_lastFileLength = host().sci(SCI_GETLENGTH);
			props[4] = formatByteSize(_lastFileLength);
			props[5] = std::to_string(host().sci(SCI_GETLINECOUNT));
			std::string langName = _langInfo.name;
			for (char& c : langName)
				c = char(std::tolower(static_cast<unsigned char>(c)));
			props[6] = langName;
			if (!langName.empty())
				langName[0] = char(std::toupper(static_cast<unsigned char>(langName[0])));
			props[7] = langName;
			for (char& c : langName)
				c = char(std::toupper(static_cast<unsigned char>(c)));
			props[8] = langName;
			props[9] = std::to_string(host().sci(SCI_GETCURRENTPOS) + 1);

			_currentDir = p.has_parent_path() ? p.parent_path().string() : std::string();
			std::string workspace, absolutePathWorkspace, repoUrl;
			if (SearchWorkspace(_currentDir, workspace, absolutePathWorkspace, repoUrl))
			{
				props[10] = workspace;
				_fileFilter.LoadGitignore((fs::path(absolutePathWorkspace) / ".gitignore").string());
			}
			else
				props[10] = lastFolderName(_currentDir);
			_repositoryUrl = repoUrl;
			_idling = oldLine == props[2] && oldColumn == props[3] && oldFileLength == _lastFileLength;
		}

		// the format with its %(...) tags replaced (at most 127 bytes)
		std::string WriteFormat(const std::string& format) const
		{
			std::string out;
			for (size_t i = 0; i < format.size() && out.size() < MAX_FORMAT_BUF - 1; i++)
			{
				bool replaced = false;
				if (format[i] == '%' && i + 2 < format.size() && format[i + 1] == '(')
					for (size_t k = 0; k < TOKEN_COUNT; k++)
						if (format.compare(i, std::strlen(TOKENS[k]), TOKENS[k]) == 0)
						{
							out += props[k];
							i += std::strlen(TOKENS[k]) - 1;
							replaced = true;
							break;
						}
				if (!replaced)
					out += format[i];
			}
			if (out.size() > MAX_FORMAT_BUF - 1)
				out.resize(MAX_FORMAT_BUF - 1);
			return out;
		}

		bool IsFileInfoEmpty() const { return _name.empty(); }
		const LanguageInfo& GetLanguageInfo() const { return _langInfo; }
		const std::string& GetCurrentRepositoryUrl() const { return _repositoryUrl; }
		bool IsCurrentFilePrivate() const { return _fileFilter.IsPrivate((fs::path(_currentDir) / _name).string()); }
		bool IsTextEditorIdling() const { return _idling; }

	private:
		static bool SearchWorkspace(fs::path currentDir, std::string& workspace, std::string& absolutePathWorkspace, std::string& repoUrl)
		{
			std::error_code ec;
			while (!currentDir.empty())
			{
				const bool gitignore = fs::exists(currentDir / ".gitignore", ec);
				const bool gitFolder = fs::exists(currentDir / ".git", ec);
				if (gitFolder || gitignore)
				{
					absolutePathWorkspace = currentDir.string();
					workspace = lastFolderName(currentDir.string());
					if (gitFolder)
						GetRepositoryUrl((currentDir / ".git" / "config").string(), repoUrl);
					return true;
				}
				const fs::path parent = currentDir.parent_path();
				if (parent == currentDir) // root reached
					break;
				currentDir = parent;
			}
			return false;
		}

		static void GetRepositoryUrl(const std::string& fileConfig, std::string& url)
		{
			std::ifstream file(fileConfig);
			if (!file)
			{
				url.clear();
				return;
			}
			std::string line;
			bool inRemoteOrigin = false;
			while (std::getline(file, line))
			{
				if (!line.empty() && line[0] == '[')
					inRemoteOrigin = line.find("[remote \"origin\"]") != std::string::npos;
				else if (inRemoteOrigin)
				{
					const size_t pos = line.find("url = ");
					if (pos == std::string::npos)
						continue;
					url = line.substr(pos + 6);
					if (!url.empty() && url.back() == '\r')
						url.pop_back();
					if (url.rfind("git@", 0) == 0)
					{
						const size_t colonPos = url.find(':');
						if (colonPos != std::string::npos)
							url = "https://" + url.substr(4, colonPos - 4) + "/" + url.substr(colonPos + 1);
					}
					else if (url.rfind("http://", 0) == 0)
						url.replace(0, 7, "https://");
					break;
				}
			}
		}

		std::string props[TOKEN_COUNT];
		std::string _name, _extension, _currentDir, _repositoryUrl;
		LanguageInfo _langInfo;
		FileFilter _fileFilter;
		bool _idling = false;
		int64_t _lastFileLength = 0;
	};

	// ---- RichPresence (PluginDiscord) ----

	void discordErrorCallback(const std::string& /*message*/) {} // upstream: printf to its debug console

	class RichPresence
	{
	public:
		~RichPresence() { Close(); }

		void InitializePresence()
		{
			if (!_callbacks && configManager().get().enable)
			{
				_callbacks = std::make_unique<BasicThread>([this](BasicThread& t) { CallBacks(t); });
				_idleTimer = std::make_unique<BasicThread>([this](BasicThread& t) { IdlingTimer(t); });
			}
		}

		void Update()
		{
			_editorInfo.LoadEditorStatus();
			const PluginConfig config = configManager().get();
			Presence p;
			{
				std::lock_guard<std::mutex> lock(_mutex);
				_p.enableButtonRepository = config.buttonRepository;
				_p.details = _p.state = _p.repositoryUrl = "";
				if (config.hideIfPrivate && !_editorInfo.IsFileInfoEmpty() && _editorInfo.IsCurrentFilePrivate())
				{
					_p.details = "Private File";
					_p.smallText = "";
					_p.largeText = NPP_NAME;
					_p.largeImage = NPP_DEFAULTIMAGE;
				}
				else
				{
					UpdateAssets(config);
					if (config.buttonRepository)
						_p.repositoryUrl = _editorInfo.GetCurrentRepositoryUrl();
					if (!_editorInfo.IsFileInfoEmpty())
					{
						if (!config.hideDetails)
							_p.details = _editorInfo.WriteFormat(config.detailsFormat);
						if (!config.hideState)
							_p.state = _editorInfo.WriteFormat(config.stateFormat);
					}
				}
				p = _p;
				_pTemp = _p;
			}
			if (_drp.IsConnected())
				_drp.SetPresence(p, _editorInfo.IsTextEditorIdling(), discordErrorCallback);
		}

		void Close()
		{
			_callbacks.reset();
			_idleTimer.reset();
			_drp.Close(discordErrorCallback);
		}

	private:
		void UpdateAssets(const PluginConfig& config)
		{
			_p.smallText = _p.smallImage = _p.largeText = _p.largeImage = "";
			if (!config.langImage || _editorInfo.IsFileInfoEmpty())
			{
				_p.largeImage = NPP_DEFAULTIMAGE;
				_p.largeText = NPP_NAME;
			}
			else
			{
				_p.largeImage = _editorInfo.GetLanguageInfo().largeImage;
				_p.largeText = _editorInfo.WriteFormat(config.largeTextFormat);
				if (_p.largeImage != NPP_DEFAULTIMAGE)
				{
					_p.smallImage = NPP_DEFAULTIMAGE;
					_p.smallText = NPP_NAME;
				}
			}
		}

		void Connect(BasicThread& t)
		{
			while (t.keepRunning())
			{
				if (_drp.Connect(configManager().get().clientId, discordErrorCallback))
					break;
				t.sleep(RPC_TIME_RECONNECTION);
			}
		}

		void CallBacks(BasicThread& t)
		{
			try
			{
				// a new start timestamp only at the first connection (kept through reconnections)
				bool shouldInitializeTime = true;
				while (t.keepRunning())
				{
					Connect(t);
					if (!t.keepRunning())
						return;
					Presence pTemp;
					{
						std::lock_guard<std::mutex> lock(_mutex);
						if (shouldInitializeTime)
						{
							_p.startTime = nowSeconds();
							_pTemp.startTime = _p.startTime;
							shouldInitializeTime = false;
						}
						pTemp = _pTemp;
					}
					_drp.SetPresence(pTemp, false, discordErrorCallback);
					while (t.keepRunning())
					{
						_drp.Update(discordErrorCallback);
						if (!t.keepRunning() || !_drp.IsConnected())
							break;
						t.sleep(RPC_UPDATE_TIME);
					}
				}
			}
			catch (const std::exception& e)
			{
				queueErrorMessage(e.what());
			}
		}

		void IdlingTimer(BasicThread& t)
		{
			try
			{
				bool isIdling = false;
				while (t.keepRunning())
				{
					if (!t.sleep(THREAD_UPDATE_INTERVAL_MS))
						return;
					const PluginConfig config = configManager().get();
					if (config.hideIdleStatus)
						continue;
					if (_drp.LastUpdateTimeElapsed(config.idleTime))
					{
						if (isIdling)
							continue;
						isIdling = true;
						Presence p;
						p.details = "Idling";
						p.largeText = NPP_NAME;
						p.largeImage = NPP_IDLEIMAGE;
						{
							std::lock_guard<std::mutex> lock(_mutex);
							p.startTime = _p.startTime;
						}
						_drp.SetIdleStatus(&p, discordErrorCallback);
					}
					else if (isIdling)
					{
						isIdling = false;
						_drp.SetIdleStatus(nullptr, discordErrorCallback);
					}
				}
			}
			catch (const std::exception& e)
			{
				queueErrorMessage(e.what());
			}
		}

		DiscordRichPresence _drp;
		Presence _p;
		Presence _pTemp; // the presence for a reconnection (under _mutex)
		TextEditorInfo _editorInfo;
		std::mutex _mutex;
		std::unique_ptr<BasicThread> _callbacks; // Discord callbacks every few seconds
		std::unique_ptr<BasicThread> _idleTimer; // idle time check every second
	};

	RichPresence& rpc()
	{
		static RichPresence instance;
		return instance;
	}

	// ---- Options dialog (PluginDlgOption) ----

	QLabel* linkLabel(const QString& url, const QString& text, const QString& objectName)
	{
		auto* label = new QLabel(QStringLiteral("<a href=\"%1\">%2</a>").arg(url.toHtmlEscaped(), text.toHtmlEscaped()));
		label->setObjectName(objectName);
		label->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
		QObject::connect(label, &QLabel::linkActivated, label, [](const QString& link) { nplx::openUrl(link.toStdString()); });
		return label;
	}

	class OptionsDialog : public QDialog
	{
	public:
		explicit OptionsDialog(QWidget* parent) : QDialog(parent)
		{
			setObjectName(QStringLiteral("DiscordRPCOptions"));
			setWindowTitle(QStringLiteral("Discord RPC"));
			auto* layout = new QVBoxLayout(this);

			auto* idGroup = new QGroupBox;
			auto* idGrid = new QGridLayout(idGroup);
			_clientId = new QLineEdit;
			_clientId->setObjectName(QStringLiteral("clientId"));
			_clientId->setMaxLength(19);
			_clientId->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9]*")), _clientId));
			_clientId->setToolTip(QStringLiteral("The discord application ID. The length of the ID must be 17-19 digits and must not contain letters or any other character that is not a number."));
			idGrid->addWidget(new QLabel(QStringLiteral("Custom Application id:")), 0, 0);
			idGrid->addWidget(_clientId, 0, 1);
			QLabel* createApp = linkLabel(QStringLiteral("https://discord.com/developers/applications"), QStringLiteral("Create Discord Application"), QStringLiteral("createAppLink"));
			createApp->setAlignment(Qt::AlignRight);
			createApp->setToolTip(QStringLiteral("https://discord.com/developers/applications"));
			idGrid->addWidget(createApp, 1, 1);
			layout->addWidget(idGroup);

			auto* formatGroup = new QGroupBox;
			auto* form = new QFormLayout(formatGroup);
			_variables = new QComboBox;
			_variables->setObjectName(QStringLiteral("variables"));
			_variables->setEditable(true);
			_variables->setToolTip(QStringLiteral("All variables for details and state"));
			QStringList tags { "%(file)", "%(line)", "%(column)", "%(size)", "%(line_count)", "%(extension)", "%(lang)", "%(Lang)", "%(LANG)",
				"%(position)", "%(workspace)" };
			tags.sort(Qt::CaseInsensitive); // CBS_SORT
			_variables->addItems(tags);
			form->addRow(QStringLiteral("Variables:"), _variables);
			_details = formatEdit(QStringLiteral("detailsFormat"), QStringLiteral("File details in the rich presence"));
			_state = formatEdit(QStringLiteral("stateFormat"), QStringLiteral("State of the file in the rich presence"));
			_largeText = formatEdit(QStringLiteral("largeTextFormat"), QStringLiteral("Extra info file details in the rich presence"));
			form->addRow(QStringLiteral("Details:"), _details);
			form->addRow(QStringLiteral("State:"), _state);
			form->addRow(QStringLiteral("Large text:"), _largeText);
			layout->addWidget(formatGroup);

			auto* checks = new QGroupBox;
			auto* grid = new QGridLayout(checks);
			_enable = check(QStringLiteral("enableRpc"), QStringLiteral("Enable rich presence"), QStringLiteral("Enable or disable rich presence in discord"));
			_hideDetails = check(QStringLiteral("hideDetails"), QStringLiteral("Hide details"), QStringLiteral("Hide details of the file being edited"));
			_langIcon = check(QStringLiteral("showLangIcon"), QStringLiteral("Show language icon"),
				QStringLiteral("Shows the icon of the programming language that is being applied to the file that is being edited"));
			_hidePrivate = check(QStringLiteral("hidePrivateFiles"), QStringLiteral("Hide private files"), QStringLiteral("Hide private files from a workspace based on gitignore file"));
			_hideState = check(QStringLiteral("hideState"), QStringLiteral("Hide state"), QStringLiteral("Hide state of the file being edited"));
			_repository = check(QStringLiteral("buttonRepository"), QStringLiteral("Button view repository "), QStringLiteral("Enable a button that redirects the user to the remote repository"));
			_hideIdle = check(QStringLiteral("hideIdleStatus"), QStringLiteral("Hide idle status"), QStringLiteral("Hide the idle status after a certain amount of time has passed"));
			grid->addWidget(_enable, 0, 0);
			grid->addWidget(_hideDetails, 0, 1);
			grid->addWidget(_langIcon, 1, 0);
			grid->addWidget(_hidePrivate, 1, 1);
			grid->addWidget(_hideState, 2, 0);
			grid->addWidget(_repository, 2, 1);
			grid->addWidget(_hideIdle, 3, 0);
			layout->addWidget(checks);

			auto* buttons = new QHBoxLayout;
			auto* reset = new QPushButton(QStringLiteral("Reset"));
			reset->setObjectName(QStringLiteral("resetButton"));
			reset->setToolTip(QStringLiteral("Assign all default values including application id. Press accept to save the changes"));
			buttons->addWidget(reset);
			QLabel* help = linkLabel(QStringLiteral("https://github.com/Zukaritasu/notepadpp_rpc/blob/main/DOCUMENTATION_SETTINGS.md"), QStringLiteral("Help"), QStringLiteral("helpLink"));
			help->setToolTip(QStringLiteral("https://github.com/Zukaritasu/notepadpp_rpc/blob/main/DOCUMENTATION.md"));
			buttons->addWidget(help);
			buttons->addStretch();
			auto* cancel = new QPushButton(QStringLiteral("Cancel"));
			cancel->setObjectName(QStringLiteral("cancelButton"));
			auto* accept = new QPushButton(QStringLiteral("Accept"));
			accept->setObjectName(QStringLiteral("acceptButton"));
			accept->setDefault(true);
			buttons->addWidget(cancel);
			buttons->addWidget(accept);
			layout->addLayout(buttons);

			connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
			connect(accept, &QPushButton::clicked, this, [this] {
				if (processCommand())
					QDialog::accept();
			});
			connect(reset, &QPushButton::clicked, this, [this] {
				if (QMessageBox::information(this, QString(), QStringLiteral("Are you sure to reset the configuration to its original state?"),
						QMessageBox::Ok | QMessageBox::Cancel) != QMessageBox::Ok)
					return;
				initializeControls(PluginConfig());
			});

			initializeControls(configManager().get());
			cancel->setFocus();
		}

	private:
		QLineEdit* formatEdit(const QString& name, const QString& tip)
		{
			auto* edit = new QLineEdit;
			edit->setObjectName(name);
			edit->setToolTip(tip);
			return edit;
		}

		QCheckBox* check(const QString& name, const QString& text, const QString& tip)
		{
			auto* box = new QCheckBox(text);
			box->setObjectName(name);
			box->setToolTip(tip);
			return box;
		}

		void initializeControls(const PluginConfig& c)
		{
			// the default ID leaves the field empty
			const QString number = QString::number(c.clientId);
			_clientId->setText(number == QLatin1String(DEF_APPLICATION_ID_STR) ? QString() : number);
			_enable->setChecked(c.enable);
			_hideState->setChecked(c.hideState);
			_langIcon->setChecked(c.langImage);
			_repository->setChecked(c.buttonRepository);
			_hideDetails->setChecked(c.hideDetails);
			_hidePrivate->setChecked(c.hideIfPrivate);
			_hideIdle->setChecked(c.hideIdleStatus);
			_variables->setCurrentIndex(0);
			_details->setText(QString::fromStdString(c.detailsFormat));
			_state->setText(QString::fromStdString(c.stateFormat));
			_largeText->setText(QString::fromStdString(c.largeTextFormat));
		}

		bool applicationId(int64_t& clientId)
		{
			const QString text = _clientId->text();
			if (text.size() >= MIN_LENGTH_CLIENT_ID)
			{
				bool ok = false;
				clientId = text.toLongLong(&ok);
				if (!ok)
				{
					QMessageBox::critical(this, QLatin1String(TITLE_MBOX_DRPC), QStringLiteral("The application ID is a very large number. Enter a valid ID"));
					return false;
				}
				if (clientId >= MIN_LENGTH_CLIENT_ID)
					return true;
			}
			else if (text.isEmpty())
			{
				clientId = DEF_APPLICATION_ID; // the default ID
				return true;
			}
			QMessageBox::critical(this, QLatin1String(TITLE_MBOX_DRPC), QStringLiteral("The ID entered is invalid. The ID must be 17-19 digits"));
			return false;
		}

		bool formatField(QLineEdit* edit, std::string& out, const char* fieldName, const char* defaultValue)
		{
			QString text = edit->text();
			if (text.isEmpty())
			{
				out = defaultValue;
				return true;
			}
			for (const QChar c : text)
				if (c.unicode() > 255)
				{
					QMessageBox::warning(this, QString(), QStringLiteral("Format can only contain ANSI and Extended ANSI characters"));
					return false;
				}
			text = text.trimmed();
			if (text.isEmpty())
			{
				QMessageBox::warning(this, QString(), QStringLiteral("The text box for %1 cannot be empty").arg(QLatin1String(fieldName)));
				return false;
			}
			out = truncateFormat(text.toStdString());
			return true;
		}

		bool processCommand()
		{
			int64_t clientId = 0;
			if (!applicationId(clientId))
				return false;
			const PluginConfig config = configManager().get();
			PluginConfig copy = config;
			copy.clientId = clientId;
			copy.enable = _enable->isChecked();
			copy.hideState = _hideState->isChecked();
			copy.langImage = _langIcon->isChecked();
			copy.buttonRepository = _repository->isChecked();
			copy.hideDetails = _hideDetails->isChecked();
			copy.hideIfPrivate = _hidePrivate->isChecked();
			copy.hideIdleStatus = _hideIdle->isChecked();
			if (!formatField(_details, copy.detailsFormat, "details", DEF_DETAILS_FORMAT)
				|| !formatField(_state, copy.stateFormat, "state", DEF_STATE_FORMAT)
				|| !formatField(_largeText, copy.largeTextFormat, "large text", DEF_LARGE_TEXT_FORMAT))
				return false;
			if (copy == config)
				return true;
			if (!configManager().set(copy, true))
				return false;
			if (!copy.enable)
				rpc().Close();
			else
			{
				if (clientId != config.clientId)
					QMessageBox::information(this, QString(), QStringLiteral("For the new application ID to work, you must close and reopen NotePadLX"));
				rpc().InitializePresence();
				rpc().Update();
			}
			return true;
		}

		QLineEdit* _clientId {};
		QComboBox* _variables {};
		QLineEdit* _details {};
		QLineEdit* _state {};
		QLineEdit* _largeText {};
		QCheckBox* _enable {};
		QCheckBox* _hideDetails {};
		QCheckBox* _langIcon {};
		QCheckBox* _hidePrivate {};
		QCheckBox* _hideState {};
		QCheckBox* _repository {};
		QCheckBox* _hideIdle {};
	};

	// ---- menu ----

	void openPluginOptionsDialog()
	{
		OptionsDialog dialog(static_cast<QWidget*>(host().data()._nppHandle));
		dialog.exec();
	}

	void openConfigurationFile()
	{
		const std::string path = ConfigManager::path();
		std::error_code ec;
		if (!fs::exists(path, ec) && !configManager().save())
			return;
		host().npp(NPPM_DOOPEN_UTF8, 0, reinterpret_cast<LPARAM>(path.c_str()));
	}

	void about() { nplx::showAbout(NPLX_PORT_INFO, aboutText); }

	FuncItem funcItem[4];
	bool started = false;

	struct Init
	{
		Init()
		{
			nplx::setItemName(funcItem[0], "Options");
			funcItem[0]._pFunc = openPluginOptionsDialog;
			nplx::setItemName(funcItem[1], ""); // separator
			nplx::setItemName(funcItem[2], "Edit configuration file");
			funcItem[2]._pFunc = openConfigurationFile;
			nplx::setItemName(funcItem[3], "About");
			funcItem[3]._pFunc = about;
		}
	} init;

	// upstream does this in setInfo (the kit has no setInfo hook): at the first notification
	void start()
	{
		if (started)
			return;
		started = true;
		try
		{
			configManager().load();
		}
		catch (const std::exception& e)
		{
			showError(e.what());
		}
		rpc().InitializePresence();
	}

	void notify(SCNotification* n)
	{
		start();
		switch (n->nmhdr.code)
		{
			case NPPN_READY:
			case NPPN_BUFFERACTIVATED:
			case NPPN_FILERENAMED:
			case NPPN_LANGCHANGED:
			case SCN_UPDATEUI:
				rpc().Update();
				break;
			case NPPN_SHUTDOWN:
				rpc().Close();
				break;
			default:
				break;
		}
	}

	LRESULT message(UINT, WPARAM, LPARAM) { return TRUE; }
}

NPLX_PLUGIN_ENTRY_POINTS("Discord Rich Presence", funcItem, 4, notify, message)
