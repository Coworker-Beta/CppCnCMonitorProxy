// CnCNet / GameSurge IRC protocol implementation.
#include "cncnet/CncNetIrcClient.h"

#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <Lmcons.h>
#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Advapi32.lib")

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "utils/StringUtils.h"

namespace cncnet {
namespace fs = std::filesystem;
using Clock = std::chrono::system_clock;

bool InitializeNetworking(std::string& errorMessage) {
    WSADATA wsa{};
    const int result = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (result != 0) {
        errorMessage = "WSAStartup 初始化失败，错误码=" + std::to_string(result);
        return false;
    }
    errorMessage.clear();
    return true;
}

void CleanupNetworking() {
    WSACleanup();
}
const char* const kGameVersion = "3.3.6";   //当前心灵终结的游戏版本

const char* const kLocalGame = "MO";  //心灵终结的机器码前缀

static constexpr const char* kChatChannel = "#cncnet-mo";  //心灵终结的公共聊天频道

static constexpr const char* kBroadcastChannel = "#cncnet-mo-games";  //心灵终结的游戏主频道，这是你看到的左侧游戏房间栏

static constexpr const char* kDefaultCustomGameChannel = "#cncnet-mo-game8132183";  //开房间后，若没有对channel name进行设置，则默认使用此channel name

static constexpr const char* kDefaultCustomTunnel = "175.178.174.40:50000";  //开房间后，若没有设置tunnel server addr，则使用此tunnel server

const char* const kIdentityCsvFileName = "cncnet_identities.csv";  //记录cnc登入/登出的  机器码哈希 + ID + IP4哈希（服务器下发） 的csv文件

static constexpr const char* kDefaultRoomLogFileName = "cncnet_room_changes.log";  //记录cncnet所有房间进出人的变化的日志

const char* const kDefaultRoomArchiveLogFileName = "cncnet_room_history_archive.log";  //

static constexpr int kAutoArchiveHistoryEventLimit = 50000;

static constexpr int kAutoArchiveHistoryEventKeep = 10000;

static constexpr int kCustomGameBroadcastIntervalSeconds = 8;

static constexpr char const* kChannelPassword = "ra1-derp";  //心灵终结频道进入时，带有一个密码。原本的xna client包含该密码


struct ServerEndpoint {
    std::string host;
    int port;
};

static const std::vector<ServerEndpoint> kServers = {
    {"irc.gamesurge.net", 6667},
    {"Gameservers.NJ.US.GameSurge.net", 6667},
    {"ColoCrossing.IL.US.GameSurge.net", 6667},
    {"Burstfire.UK.EU.GameSurge.net", 6667},
    {"TAL.DE.EU.GameSurge.net", 6667},
};
//进入cnc时，需要尝试连接的服务器


static std::string ToLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

static bool IEquals(const std::string& a, const std::string& b) {
    return ToLower(a) == ToLower(b);
}

static bool StartsWithI(const std::string& s, const std::string& prefix) {
    if (s.size() < prefix.size()) return false;
    return IEquals(s.substr(0, prefix.size()), prefix);
}

static bool ContainsI(const std::string& s, const std::string& needle) {
    return ToLower(s).find(ToLower(needle)) != std::string::npos;
}

static std::string Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace((unsigned char)s[a])) ++a;
    size_t b = s.size();
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

static std::string TrimEndCR(const std::string& s) {
    if (!s.empty() && s.back() == '\r') return s.substr(0, s.size() - 1);
    return s;
}
bool IsQuitCommand(const std::string& line) {
    return IEquals(Trim(line), "/quit");
}

static std::vector<std::string> Split(const std::string& s, char sep, bool removeEmpty = false) {
    std::vector<std::string> out;
    std::string cur;
    std::istringstream iss(s);
    while (std::getline(iss, cur, sep)) {
        if (!removeEmpty || !cur.empty()) out.push_back(cur);
    }
    if (!removeEmpty && !s.empty() && s.back() == sep) out.emplace_back();
    return out;
}

static std::vector<std::string> SplitWhitespace(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream iss(s);
    std::string x;
    while (iss >> x) out.push_back(x);
    return out;
}

static std::string Join(const std::vector<std::string>& v, const std::string& sep) {
    std::ostringstream os;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) os << sep;
        os << v[i];
    }
    return os.str();
}

static std::string EscapeTsv(std::string s) {
    for (char& c : s) {
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    }
    return s;
}

static std::string NowUtcString() {
    auto now = Clock::now();
    std::time_t t = Clock::to_time_t(now);
    std::tm tm{};
    gmtime_s(&tm, &t);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%d %H:%M:%SZ");
    return os.str();
}

static std::string FileTimestamp() {
    auto now = Clock::now();
    std::time_t t = Clock::to_time_t(now);
    std::tm tm{};
    gmtime_s(&tm, &t);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y%m%d_%H%M%S");
    return os.str();
}

static bool IsIPv4Like(const std::string& s) {
    int dots = 0;
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (c == '.') { ++dots; continue; }
        if (!std::isdigit(c)) return false;
    }
    return dots == 3;
}

static std::string ExtractIPv4FromHost(const std::string& host) {
    // Try to extract any dotted IPv4 from the IRC host string.
    for (size_t i = 0; i < host.size(); ++i) {
        if (!std::isdigit((unsigned char)host[i])) continue;
        size_t j = i;
        while (j < host.size() && (std::isdigit((unsigned char)host[j]) || host[j] == '.')) ++j;
        std::string cand = host.substr(i, j - i);
        if (IsIPv4Like(cand)) return cand;
        i = j;
    }
    return "";
}

static std::string NormalizeNickToken(std::string nick) {
    nick = Trim(nick);
    while (!nick.empty() && (nick[0] == '@' || nick[0] == '+' || nick[0] == '%' || nick[0] == '&' || nick[0] == '~')) {
        nick.erase(nick.begin());
    }
    return nick;
}

static std::string ExtractNickFromPrefix(const std::string& prefix) {
    size_t bang = prefix.find('!');
    if (bang == std::string::npos) return prefix;
    return prefix.substr(0, bang);
}


std::string MakeRandomNick() {
    static constexpr char kFirstChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    static constexpr char kRestChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_`";

    std::random_device rd;
    std::mt19937 rng(rd());
	std::uniform_int_distribution<int> lenDist(3, 9);                                   //生成随机长度昵称，长度介于3到9
    std::uniform_int_distribution<size_t> firstDist(0, sizeof(kFirstChars) - 2);
    std::uniform_int_distribution<size_t> restDist(0, sizeof(kRestChars) - 2);

    const int len = lenDist(rng);
    std::string nick;
    nick.reserve(static_cast<size_t>(len));
    nick.push_back(kFirstChars[firstDist(rng)]);
    for (int i = 1; i < len; ++i) {
        nick.push_back(kRestChars[restDist(rng)]);
    }
    return nick;
}

std::string SanitizeNick(std::string nick) {
    nick = Trim(nick);
    if (nick.empty()) nick = MakeRandomNick();
    std::string out;
    for (unsigned char c : nick) {
        if (std::isalnum(c) || c == '_' || c == '-' || c == '[' || c == ']' || c == '`' || c == '^' || c == '{' || c == '}') {
            out.push_back((char)c);
        }
    }
    if (out.empty()) out = MakeRandomNick();
    if (std::isdigit((unsigned char)out[0])) out.insert(out.begin(), 'M');
    return out;
}

static std::string Fnv6Hex(const std::string& input) {
    uint32_t h = 2166136261u;
    for (unsigned char c : input) {
        h ^= c;
        h *= 16777619u;
    }
    h &= 0xFFFFFFu;
    std::ostringstream os;
    os << std::hex << std::nouppercase << std::setw(6) << std::setfill('0') << h;
    return os.str();
}

static std::string MakeRandomLowerHex(size_t length) {
    static constexpr char kHexChars[] = "0123456789abcdef";

    std::random_device rd;
    std::mt19937 rng(rd());
    std::uniform_int_distribution<size_t> dist(0, sizeof(kHexChars) - 2);

    std::string out;
    out.reserve(length);
    for (size_t i = 0; i < length; ++i) {
        out.push_back(kHexChars[dist(rng)]);
    }
    return out;
}

std::string DefaultIdentForNick(const std::string& nick) {
    (void)nick;
    return std::string("MO.") + MakeRandomLowerHex(6);
}

static std::vector<std::string> ReadAllLines(const std::string& path) {
    std::vector<std::string> lines;
    std::ifstream f(path, std::ios::binary);
    if (!f) return lines;
    std::string line;
    while (std::getline(f, line)) {
        lines.push_back(TrimEndCR(line));
    }
    return lines;
}

static void AppendUniqueLines(const std::string& path, const std::vector<std::string>& lines, std::unordered_set<std::string>& known) {
    if (known.empty()) {
        for (const auto& l : ReadAllLines(path)) known.insert(l);
    }
    std::ofstream f(path, std::ios::binary | std::ios::app);
    if (!f) return;
    for (const auto& l : lines) {
        if (l.empty()) continue;
        if (known.insert(l).second) {
            f << l << "\n";
        }
    }
}

struct IrcMessage {
    std::string prefix;
    std::string command;
    std::vector<std::string> params;

    static IrcMessage Parse(const std::string& line) {
        IrcMessage msg;
        size_t index = 0;
        if (!line.empty() && line[0] == ':') {
            size_t sp = line.find(' ');
            if (sp == std::string::npos) return msg;
            msg.prefix = line.substr(1, sp - 1);
            index = sp + 1;
        }
        size_t trailing = line.find(" :", index);
        std::string middle;
        std::optional<std::string> trail;
        if (trailing != std::string::npos) {
            middle = line.substr(index, trailing - index);
            trail = line.substr(trailing + 2);
        }
        else {
            middle = line.substr(index);
        }
        auto parts = SplitWhitespace(middle);
        if (parts.empty()) return msg;
        msg.command = parts[0];
        for (size_t i = 1; i < parts.size(); ++i) msg.params.push_back(parts[i]);
        if (trail) msg.params.push_back(*trail);
        return msg;
    }
};

struct IrcIdentity {
    std::string nick;
    std::string ident;
    std::string ipv4;
    std::string hostRaw;
    std::string firstSeenUtc;
    std::string lastSeenUtc;
    std::string lastSource;

    std::string TripleKey() const {
        return ToLower(nick) + "|" + ToLower(ident) + "|" + ipv4;
    }

    std::string ToCsv() const {
        return EscapeTsv(nick) + "," + EscapeTsv(ident) + "," + EscapeTsv(ipv4) + "," + EscapeTsv(hostRaw) + "," + firstSeenUtc + "," + lastSeenUtc + "," + EscapeTsv(lastSource);
    }
};

struct WatchRule {
    int id = 0;
    std::string type;   // nick / machine / ip
    std::string value;
    std::string note;
};

struct HostedGameInfo {
    std::string hostName;
    std::string gameVersion;
    int maxPlayers = 0;
    std::string channelName;
    std::string roomName;
    std::string flags;
    std::vector<std::string> players;
    std::string mapName;
    std::string gameMode;
    std::string tunnelHost;
    int tunnelPort = 0;
    std::string matchId;
    std::string lastSeenUtc;

    bool Locked() const { return flags.size() > 0 && BoolChar(flags[0]); }
    bool Passworded() const { return flags.size() > 1 && BoolChar(flags[1]); }
    bool RemoveFromList() const { return flags.size() > 2 && BoolChar(flags[2]); }
    bool IsLoadedGame() const { return flags.size() > 3 && BoolChar(flags[3]); }
    bool IsLadder() const { return flags.size() > 4 && BoolChar(flags[4]); }

    std::string RoomKey() const {
        if (!channelName.empty()) return ToLower(channelName);
        return ToLower(hostName + "|" + roomName);
    }

    static bool BoolChar(char c) {
        return c == '1' || c == 't' || c == 'T' || c == 'y' || c == 'Y';
    }

    static std::optional<HostedGameInfo> TryParseGameR8(const std::string& hostName, const std::string& ctcp) {
        if (ctcp.rfind("GAME ", 0) != 0) return std::nullopt;
        std::string payload = ctcp.substr(5);
        auto parts = Split(payload, ';', true);
        if (parts.size() != 11) return std::nullopt;
        if (parts[0] != "R8") return std::nullopt;

        HostedGameInfo g;
        g.hostName = hostName;
        g.gameVersion = parts[1];
        try { g.maxPlayers = std::stoi(parts[2]); }
        catch (...) { g.maxPlayers = 0; }
        g.channelName = parts[3];
        g.roomName = parts[4];
        g.flags = parts[5];
        for (auto& p : Split(parts[6], ',', true)) g.players.push_back(Trim(p));
        g.mapName = parts[7];
        g.gameMode = parts[8];
        std::string tunnel = parts[9];
        size_t colon = tunnel.rfind(':');
        if (colon != std::string::npos) {
            g.tunnelHost = tunnel.substr(0, colon);
            try { g.tunnelPort = std::stoi(tunnel.substr(colon + 1)); }
            catch (...) { g.tunnelPort = 0; }
        }
        else {
            g.tunnelHost = tunnel;
        }
        g.matchId = parts[10];
        g.lastSeenUtc = NowUtcString();
        return g;
    }
};

struct CustomGameStatus {
    std::string channelName = kDefaultCustomGameChannel;
    std::string roomName = "房间名";
    std::string players = "A,B,C,D,E,F,G,H";
    std::string mapName = "地图名字";
    std::string gameMode = "模式名";

    std::string BuildGameCtcp() const {
        return std::string("GAME R8;") + kGameVersion + ";8;" + channelName + ";" + roomName +
            ";00000;" + players + ";" + mapName + ";" + gameMode + ";" + kDefaultCustomTunnel + ";0";
    }

    std::string BuildGameCtcp(const std::string& flags) const {
        return std::string("GAME R8;") + kGameVersion + ";" + std::to_string(PlayerCount()) + ";" +
            channelName + ";" + roomName + ";" + flags + ";" + players + ";" + mapName + ";" +
            gameMode + ";" + kDefaultCustomTunnel + ";0";
    }

    int PlayerCount() const {
        int count = 0;
        for (auto& p : Split(players, ',', true)) {
            if (!Trim(p).empty()) ++count;
        }
        return count > 0 ? count : 1;
    }
};


static std::string EventTypeToChinese(const std::string& eventType) {
    if (eventType == "ROOM_CREATED") return "房间创建";
    if (eventType == "ROOM_UPDATED") return "房间更新";
    if (eventType == "ROOM_REMOVED") return "房间移除";
    if (eventType == "PLAYER_ENTERED") return "玩家进入";
    if (eventType == "PLAYER_LEFT") return "玩家退出";
    return eventType;
}

struct RoomChangeEvent {
    std::string timestampUtc;
    std::string eventType;
    std::string playerNick;
    std::string playerMachine;
    std::string playerIPv4;
    std::string playerHostRaw;
    std::string roomName;
    std::string roomChannel;
    std::string roomHostNick;
    std::string roomHostMachine;
    std::string roomHostIPv4;
    std::string roomHostRaw;
    std::string map;
    std::string mode;
    std::string players;
    std::string source;
    std::string details;

    std::string ToTsv() const {
        std::vector<std::string> fields = {
            timestampUtc, eventType, playerNick, playerMachine, playerIPv4, playerHostRaw,
            roomName, roomChannel, roomHostNick, roomHostMachine, roomHostIPv4, roomHostRaw,
            map, mode, players, source, details
        };
        for (auto& f : fields) f = EscapeTsv(f);
        return Join(fields, "\t");
    }

    static std::optional<RoomChangeEvent> FromTsv(const std::string& line) {
        auto f = Split(line, '\t', false);
        if (f.size() < 16) return std::nullopt;
        while (f.size() < 17) f.emplace_back();
        RoomChangeEvent e;
        e.timestampUtc = f[0]; e.eventType = f[1]; e.playerNick = f[2]; e.playerMachine = f[3];
        e.playerIPv4 = f[4]; e.playerHostRaw = f[5]; e.roomName = f[6]; e.roomChannel = f[7];
        e.roomHostNick = f[8]; e.roomHostMachine = f[9]; e.roomHostIPv4 = f[10]; e.roomHostRaw = f[11];
        e.map = f[12]; e.mode = f[13]; e.players = f[14]; e.source = f[15]; e.details = f[16];
        return e;
    }

    std::string Readable() const {
        std::ostringstream os;
        os << timestampUtc << " | " << EventTypeToChinese(eventType) << " | 房间=" << roomName << " | 频道=" << roomChannel
            << " | 房主=" << roomHostNick << " 机器码=" << roomHostMachine << " IPv4=" << roomHostIPv4;
        if (!playerNick.empty()) os << " | 玩家=" << playerNick << " 机器码=" << playerMachine << " IPv4=" << playerIPv4;
        if (!map.empty() || !mode.empty()) os << " | 地图=" << map << " | 模式=" << mode;
        if (!details.empty()) os << " | " << details;
        return os.str();
    }
};

class CncNetIrcClient::Impl {
public:
    explicit Impl(std::string nick, std::string ident, bool invisible)
        : nick_(std::move(nick)), ident_(std::move(ident)), invisible_(invisible) {
    }

    ~Impl() { Stop(); }

    void Start() {
        stop_ = false;
        sendThread_ = std::thread([this] { SendLoop(); });
        maintenanceThread_ = std::thread([this] { MaintenanceLoop(); });
        networkThread_ = std::thread([this] { RunForever(); });
    }

    void Stop() {
        if (stop_.exchange(true)) return;
        QueueRaw("QUIT :bye");
        FlushRoomLog(true);
        SaveIdentitiesCsv(false);
        closesocket_safe();
        sendCv_.notify_all();
        if (networkThread_.joinable()) networkThread_.join();
        if (sendThread_.joinable()) sendThread_.join();
        if (maintenanceThread_.joinable()) maintenanceThread_.join();
    }

    void QueueRaw(const std::string& line) {
        if (Trim(line).empty()) return;
        {
            std::lock_guard<std::mutex> g(sendMutex_);
            sendQueue_.push(line);
        }
        sendCv_.notify_all();
    }

    void QueueWhoRefresh() {
        QueueRaw(std::string("WHO ") + kBroadcastChannel);
        if (!invisible_) {
            QueueRaw(std::string("WHO ") + kChatChannel);
        }
        lastWhoQueued_ = Clock::now();
    }

    bool IsStopping() const { return stop_; }

    std::string GetCncId() const {
        std::lock_guard<std::mutex> g(nickMutex_);
        return nick_;
    }

    std::string SetCncId(std::string nick) {
        nick = SanitizeNick(std::move(nick));
        {
            std::lock_guard<std::mutex> g(nickMutex_);
            nick_ = nick;
        }

        if (_connected) {
            QueueRaw("NICK " + nick);
        }

        return nick;
    }

    void ProcessCommand(const std::string& rawLine) {
        std::string line = Trim(rawLine);
        if (line.empty()) return;
        if (IEquals(line, "/help")) { PrintHelp(); return; }
        if (IEquals(line, "/quit")) { Stop(); return; }
        if (StartsWithI(line, "/raw ")) { QueueRaw(line.substr(5)); return; }
        if (StartsWithI(line, "/msg ")) { QueueRaw(std::string("PRIVMSG ") + kChatChannel + " :" + line.substr(5)); return; }
        if (IEquals(line, "/rooms")) { PrintCurrentRooms(); return; }
        if (IEquals(line, "/ids")) { PrintIdentities(); return; }
        if (IEquals(line, "/saveids")) { SaveIdentitiesCsv(true); return; }
        if (IEquals(line, "/who")) { QueueWhoRefresh(); std::cout << "[成功] 已请求刷新 WHO 在线信息。\n"; return; }
        if (StartsWithI(line, "/watch ")) { HandleWatchCommand(Trim(line.substr(7))); return; }
        if (StartsWithI(line, "/mark ")) { HandleWatchCommand(Trim(line.substr(6))); return; }
        if (StartsWithI(line, "/roomlog")) { HandleRoomLogCommand(line.size() > 8 ? Trim(line.substr(8)) : "status"); return; }
        if (StartsWithI(line, "/changes")) { int n = ParseOptionalInt(line.size() > 8 ? Trim(line.substr(8)) : "", 50); PrintRecentRoomChanges(n); return; }
        if (StartsWithI(line, "/online")) { HandleOnlineCommand(line.size() > 7 ? Trim(line.substr(7)) : ""); return; }
        if (StartsWithI(line, "/where")) { HandleOnlineCommand(line.size() > 6 ? Trim(line.substr(6)) : ""); return; }
        if (StartsWithI(line, "/find")) { HandleOnlineCommand(line.size() > 5 ? Trim(line.substr(5)) : ""); return; }
        if (StartsWithI(line, "/hosthistory")) { HandleHostHistoryCommand(line.size() > 12 ? Trim(line.substr(12)) : ""); return; }
        if (StartsWithI(line, "/roomhistory")) { HandleRoomHistoryCommand(line.size() > 12 ? Trim(line.substr(12)) : ""); return; }
        if (StartsWithI(line, "/roominfo")) { HandleRoomInfoCommand(line.size() > 9 ? Trim(line.substr(9)) : ""); return; }
        if (StartsWithI(line, "/roomfind")) { HandleRoomInfoCommand(line.size() > 9 ? Trim(line.substr(9)) : ""); return; }
        if (StartsWithI(line, "/findroom")) { HandleRoomInfoCommand(line.size() > 9 ? Trim(line.substr(9)) : ""); return; }
        if (StartsWithI(line, "/openroom")) { HandleOpenRoomCommand(line.size() > 9 ? Trim(line.substr(9)) : ""); return; }
        if (StartsWithI(line, "/hostroom")) { HandleOpenRoomCommand(line.size() > 9 ? Trim(line.substr(9)) : ""); return; }
        if (StartsWithI(line, "/gamestatus")) { HandleGameStatusCommand(line.size() > 11 ? Trim(line.substr(11)) : ""); return; }
        if (StartsWithI(line, "/gamestate")) { HandleGameStatusCommand(line.size() > 10 ? Trim(line.substr(10)) : ""); return; }
        if (IEquals(line, "/status")) { PrintStatus(); return; }
        std::cout << "未知命令。输入 /help 查看命令帮助。\n";
    }

    static void PrintHelp() {
        std::cout << "\n可用命令：\n"
            << "  /rooms                         显示当前缓存的房间列表\n"
            << "  /ids                           显示已记录的唯一 玩家ID + 机器码 + IPv4\n"
            << "  /changes [n]                   显示最近 n 条房间变化，默认 50 条\n"
            << "  /online <value>                自动按 玩家ID / 机器码 / IPv4 查询是否在线\n"
            << "  /online nick <name>            查询指定玩家ID是否在线，并显示所在房间\n"
            << "  /online machine <code>         查询指定机器码/ident是否在线\n"
            << "  /online ip <ipv4>              查询指定 IPv4 是否在线\n"
            << "  /where <value>                 /online <value> 的别名\n"
            << "  /find <value>                  /online <value> 的别名\n"
            << "  /hosthistory <value>           按 玩家ID / 机器码 / IPv4 查询开房历史\n"
            << "  /hosthistory nick <name>       按玩家ID查询开房历史\n"
            << "  /hosthistory machine <code>    按机器码/ident查询开房历史\n"
            << "  /hosthistory ip <ipv4>         按 IPv4 查询开房历史\n"
            << "  /roomhistory <channel> <host> [file]  导出指定房间完整变化历史到 .log，并跳过已写过的行\n"
            << "  /roominfo <value>              按 玩家ID / 机器码 / IPv4 / 房间名 / 频道名 查询房间信息\n"
            << "  /roominfo nick <name>          查询包含该玩家ID的房间\n"
            << "  /roominfo machine <code>       查询包含该机器码/ident的房间\n"
            << "  /roominfo ip <ipv4>            查询包含该 IPv4 的房间\n"
            << "  /roominfo room <roomName>      按房间名查询房间\n"
            << "  /roominfo channel <channel>    按频道名查询房间\n"
            << "  /roomfind <value>              /roominfo <value> 的别名\n"
            << "  /openroom [channel]            开启/加入自定义房间频道并发送开房包；默认 " << kDefaultCustomGameChannel << "\n"
            << "  /hostroom [channel]            /openroom 的别名\n"
            << "  /gamestatus <房间名>|<A,B,C,D,E,F,G,H>|<地图名字>|<模式名>\n"
            << "                                  按固定 GAME R8 模板广播房间状态；玩家显示为 A E / B F / C G / D H\n"
            << "  /gamestatus show               显示当前自定义 GAME R8 包\n"
            << "  /watch nick <name> [note]      标记玩家ID；当该玩家进入房间时提示\n"
            << "  /watch machine <code> [note]   标记机器码；当该机器码进入房间时提示\n"
            << "  /watch ip <ipv4> [note]        标记 IPv4；当该 IPv4 进入房间时提示\n"
            << "  /watch list                    显示所有标记规则\n"
            << "  /watch remove <id>             删除指定标记规则\n"
            << "  /watch clear                   清空所有标记规则\n"
            << "  /roomlog status                显示房间日志状态\n"
            << "  /roomlog on                    启用自动写入 .log\n"
            << "  /roomlog off                   关闭自动写入 .log\n"
            << "  /roomlog interval <seconds>    设置自动保存间隔，最小 5 秒\n"
            << "  /roomlog file <path>           设置房间日志文件路径\n"
            << "  /roomlog flush                 立即追加待写入的房间日志，并跳过已写过的完全相同行\n"
            << "  /saveids                       立即保存身份记录 CSV\n"
            << "  /who                           刷新 MO 频道的 WHO 在线信息\n"
            << "  /msg <text>                    向频道发送聊天消息：" << kChatChannel << "\n"
            << "  /raw <IRC command>             发送原始 IRC 命令行\n"
            << "  /status                        显示连接和缓存状态\n"
            << "  /quit                          退出程序\n\n";
    }

    void PrintCurrentRooms() {
        std::lock_guard<std::mutex> g(roomMutex_);
        std::cout << "\n========== 当前缓存房间 ==========" << std::endl;
        if (roomsByKey_.empty()) {
            std::cout << "(空)\n";
        }
        else {
            int i = 0;
            std::vector<HostedGameInfo> rooms;
            for (auto& kv : roomsByKey_) rooms.push_back(kv.second);
            std::sort(rooms.begin(), rooms.end(), [](const auto& a, const auto& b) { return ToLower(a.roomName) < ToLower(b.roomName); });
            for (auto& r : rooms) {
                auto host = FindIdentity(r.hostName);
                std::cout << "[" << i++ << "] " << r.roomName << " | 房主=" << r.hostName
                    << " | 机器码=" << (host ? host->ident : "") << " | IPv4=" << (host ? host->ipv4 : "")
                    << " | 玩家数=" << r.players.size() << "/" << r.maxPlayers
                    << " | 地图=" << r.mapName << " | 模式=" << r.gameMode
                    << " | 频道=" << r.channelName << "\n";
                std::cout << "    玩家=" << Join(r.players, ", ") << "\n";
            }
        }
        std::cout << "=================================\n\n";
    }

    void PrintIdentities() {
        std::vector<IrcIdentity> list;
        {
            std::lock_guard<std::mutex> g(identityMutex_);
            for (auto& kv : uniqueIdentitiesByTriple_) list.push_back(kv.second);
        }
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return ToLower(a.nick) < ToLower(b.nick); });
        std::cout << "\n========== 已记录唯一 ID + 机器码 + IPv4 ==========" << std::endl;
        if (list.empty()) std::cout << "(空)\n";
        for (auto& id : list) {
            std::cout << id.nick << " | 机器码=" << id.ident << " | IPv4=" << id.ipv4 << " | 原始Host=" << id.hostRaw
                << " | 首次记录=" << id.firstSeenUtc << " | 最后记录=" << id.lastSeenUtc << " | 来源=" << id.lastSource << "\n";
        }
        std::cout << "==================================================\n\n";
    }

    void SaveIdentitiesCsv(bool verbose) {
        std::vector<IrcIdentity> list;
        {
            std::lock_guard<std::mutex> g(identityMutex_);
            for (auto& kv : uniqueIdentitiesByTriple_) list.push_back(kv.second);
        }
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.TripleKey() < b.TripleKey(); });
        std::ofstream f(kIdentityCsvFileName, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (verbose) std::cout << "[错误] 无法写入 " << kIdentityCsvFileName << "\n";
            return;
        }
        f << "Nick,MachineCode,IPv4,HostRaw,FirstSeenUtc,LastSeenUtc,LastSource\n";
        for (auto& id : list) f << id.ToCsv() << "\n";
        if (verbose) std::cout << "[成功] 已保存 " << list.size() << " 条身份记录到 " << fs::absolute(kIdentityCsvFileName).string() << "\n";
    }

    void PrintRecentRoomChanges(int count) {
        std::vector<RoomChangeEvent> events;
        {
            std::lock_guard<std::mutex> g(eventMutex_);
            int start = (int)std::max<size_t>(0, recentRoomEvents_.size() > (size_t)count ? recentRoomEvents_.size() - count : 0);
            for (size_t i = start; i < recentRoomEvents_.size(); ++i) events.push_back(recentRoomEvents_[i]);
        }
        std::cout << "\n========== 最近房间变化 ==========" << std::endl;
        if (events.empty()) std::cout << "(空)\n";
        for (auto& e : events) std::cout << e.Readable() << "\n";
        std::cout << "=================================\n\n";
    }

    void HandleWatchCommand(const std::string& args) {
        auto p = SplitWhitespace(args);
        if (p.empty() || IEquals(p[0], "list")) {
            std::lock_guard<std::mutex> g(watchMutex_);
            std::cout << "\n========== 标记规则 ==========" << std::endl;
            if (watchRules_.empty()) std::cout << "(空)\n";
            for (auto& w : watchRules_) std::cout << "[" << w.id << "] " << w.type << " " << w.value << " 备注=" << w.note << "\n";
            std::cout << "=================================\n\n";
            return;
        }
        if (IEquals(p[0], "clear")) {
            std::lock_guard<std::mutex> g(watchMutex_);
            watchRules_.clear(); watchAlertHistory_.clear();
            std::cout << "[成功] 已清空所有标记规则。\n";
            return;
        }
        if (IEquals(p[0], "remove") && p.size() >= 2) {
            int id = 0; try { id = std::stoi(p[1]); }
            catch (...) {}
            std::lock_guard<std::mutex> g(watchMutex_);
            auto old = watchRules_.size();
            watchRules_.erase(std::remove_if(watchRules_.begin(), watchRules_.end(), [&](const WatchRule& w) { return w.id == id; }), watchRules_.end());
            std::cout << (watchRules_.size() != old ? "[成功] 已删除。\n" : "[警告] 没有找到该规则。\n");
            return;
        }
        if (p.size() < 2) {
            std::cout << "用法: /watch nick|machine|ip <值> [备注]\n";
            return;
        }
        std::string type = ToLower(p[0]);
        if (type == "id") type = "nick";
        if (type != "nick" && type != "machine" && type != "ip") {
            std::cout << "用法: /watch nick|machine|ip <值> [备注]\n";
            return;
        }
        WatchRule w;
        w.type = type;
        w.value = p[1];
        if (p.size() > 2) {
            std::vector<std::string> rest(p.begin() + 2, p.end());
            w.note = Join(rest, " ");
        }
        {
            std::lock_guard<std::mutex> g(watchMutex_);
            w.id = nextWatchId_++;
            watchRules_.push_back(w);
        }
        std::cout << "[成功] 已添加标记规则: [" << w.id << "] " << w.type << " " << w.value << "\n";
    }

    void HandleRoomLogCommand(const std::string& argsRaw) {
        std::string args = Trim(argsRaw);
        if (args.empty() || IEquals(args, "status")) {
            std::lock_guard<std::mutex> g(eventMutex_);
            std::cout << "[房间日志] 启用=" << (_roomLogEnabled ? "是" : "否")
                << " 文件=" << roomLogFilePath_ << " 间隔=" << roomLogIntervalSeconds_
                << "秒 待写入=" << pendingRoomLogEvents_.size() << "\n";
            return;
        }
        if (IEquals(args, "on")) { _roomLogEnabled = true; LoadWrittenRoomLogKeys(); std::cout << "[房间日志] 已开启\n"; return; }
        if (IEquals(args, "off")) { _roomLogEnabled = false; std::cout << "[房间日志] 已关闭\n"; return; }
        if (StartsWithI(args, "interval ")) {
            int sec = ParseOptionalInt(Trim(args.substr(9)), 60);
            if (sec < 5) sec = 5;
            roomLogIntervalSeconds_ = sec;
            std::cout << "[房间日志] 保存间隔=" << sec << "\n";
            return;
        }
        if (StartsWithI(args, "file ")) {
            roomLogFilePath_ = Trim(args.substr(5));
            loadedRoomLogKeyFilePath_.clear();
            LoadWrittenRoomLogKeys();
            std::cout << "[房间日志] 文件=" << roomLogFilePath_ << "\n";
            return;
        }
        if (IEquals(args, "flush")) { FlushRoomLog(true); return; }
        std::cout << "用法: /roomlog status|on|off|interval <秒>|file <路径>|flush\n";
    }

    void HandleOnlineCommand(const std::string& argsRaw) {
        QuerySpec q = ParseQuery(argsRaw);
        if (q.value.empty()) { std::cout << "用法: /online [nick|machine|ip] <值>\n"; return; }
        auto matches = FindOnlineIdentities(q);
        if (matches.empty()) {
            std::cout << "不在线: " << q.value << "\n";
            return;
        }
        for (auto& id : matches) {
            std::cout << "在线: 玩家ID=" << id.nick << " 机器码=" << id.ident << " IPv4=" << id.ipv4 << " 原始Host=" << id.hostRaw << "\n";
            auto channels = GetOnlineChannels(id.nick);
            if (!channels.empty()) std::cout << "  IRC频道: " << Join(channels, ", ") << "\n";
            auto rooms = FindCurrentRoomsByPlayerNick(id.nick);
            if (rooms.empty()) std::cout << "  当前未检测到该玩家所在的房间。\n";
            for (auto& r : rooms) PrintOneRoom(r, "  ");
        }
    }

    void HandleHostHistoryCommand(const std::string& argsRaw) {
        QuerySpec q = ParseQuery(argsRaw);
        if (q.value.empty()) { std::cout << "用法: /hosthistory [nick|machine|ip] <值>\n"; return; }
        auto all = LoadAllRoomEventsForQueries();
        std::vector<RoomChangeEvent> matches;
        for (auto& e : all) {
            if (MatchesHost(q, e)) matches.push_back(e);
        }
        std::sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) { return a.timestampUtc < b.timestampUtc; });
        std::cout << "\n========== 开房历史 ==========" << std::endl;
        if (matches.empty()) std::cout << "(未找到)\n";
        for (auto& e : matches) std::cout << e.Readable() << "\n";
        std::cout << "==============================\n\n";
    }

    void HandleRoomHistoryCommand(const std::string& argsRaw) {
        auto p = SplitWhitespace(argsRaw);
        if (p.size() < 2) {
            std::cout << "用法: /roomhistory <频道名> <房主ID> [输出文件.log]\n";
            return;
        }
        std::string channel = p[0];
        std::string host = p[1];
        std::string out = p.size() >= 3 ? p[2] : ("roomhistory_" + SanitizeFileToken(channel) + "_" + SanitizeFileToken(host) + "_" + FileTimestamp() + ".log");
        auto all = LoadAllRoomEventsForQueries();
        std::vector<std::string> lines;
        for (auto& e : all) {
            if (IEquals(e.roomChannel, channel) && IEquals(e.roomHostNick, host)) {
                lines.push_back(e.Readable());
            }
        }
        std::unordered_set<std::string> known;
        AppendUniqueLines(out, lines, known);
        std::cout << "[成功] 已将房间历史追加到 " << fs::absolute(out).string() << ", 匹配条数=" << lines.size() << "\n";
    }

    void HandleRoomInfoCommand(const std::string& argsRaw) {
        QuerySpec q = ParseQuery(argsRaw);
        if (q.value.empty()) {
            std::cout << "用法: /roominfo [nick|machine|ip|room|channel] <值>\n";
            return;
        }
        std::cout << "\n========== 当前房间 ==========" << std::endl;
        auto current = FindCurrentRoomsByQuery(q);
        if (current.empty()) std::cout << "(未找到当前房间)\n";
        for (auto& r : current) PrintOneRoom(r, "");

        std::cout << "========== 历史房间 ==========" << std::endl;
        auto events = LoadAllRoomEventsForQueries();
        std::map<std::string, RoomChangeEvent> lastByRoom;
        for (auto& e : events) {
            if (MatchesRoomInfo(q, e)) {
                lastByRoom[ToLower(e.roomChannel + "|" + e.roomHostNick)] = e;
            }
        }
        if (lastByRoom.empty()) std::cout << "(未找到历史房间记录)\n";
        for (auto& kv : lastByRoom) std::cout << kv.second.Readable() << "\n";
        std::cout << "====================================\n\n";
    }

    void PrintStatus() {
        size_t rooms = 0, ids = 0, pending = 0, allEvents = 0;
        { std::lock_guard<std::mutex> g(roomMutex_); rooms = roomsByKey_.size(); }
        { std::lock_guard<std::mutex> g(identityMutex_); ids = uniqueIdentitiesByTriple_.size(); }
        { std::lock_guard<std::mutex> g(eventMutex_); pending = pendingRoomLogEvents_.size(); allEvents = allRoomEvents_.size(); }
        std::cout << "[状态] 已连接=" << (_connected ? "是" : "否")
            << " 已注册=" << (_registered ? "是" : "否")
            << " 房间数=" << rooms << " 唯一身份数=" << ids
            << " 内存事件数=" << allEvents << " 待写入房间日志=" << pending
            << " 房间日志=" << (_roomLogEnabled ? "开启" : "关闭") << "\n";
    }

    void FlushRoomLog(bool verbose) {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> g(eventMutex_);
            for (auto& e : pendingRoomLogEvents_) lines.push_back(e.ToTsv());
            pendingRoomLogEvents_.clear();
        }
        if (lines.empty()) {
            if (verbose) std::cout << "[房间日志] 没有待写入事件。\n";
            return;
        }
        LoadWrittenRoomLogKeys();
        AppendUniqueLines(roomLogFilePath_, lines, writtenRoomLogLineKeys_);
        if (verbose) std::cout << "[房间日志] 已写入 " << lines.size() << " 条待写入事件到 " << roomLogFilePath_ << "\n";
    }

    void HandleOpenRoomCommand(const std::string& argsRaw) {
        CustomGameStatus state;
        {
            std::lock_guard<std::mutex> g(customGameMutex_);
            std::string channel = Trim(argsRaw);
            if (!channel.empty()) {
                customGameStatus_.channelName = NormalizeCustomGameChannel(channel);
            }
            state = customGameStatus_;
        }

        const std::string password = MakeCustomRoomPassword(state.channelName);
        const int playerCount = state.PlayerCount();

        QueueRaw("JOIN " + state.channelName + " " + password);
        QueueRaw("MODE " + state.channelName + " +klnNs " + password + " " + std::to_string(playerCount));
        QueueRaw("TOPIC " + state.channelName + " :R8;mo");
        QueueCtcpNotice(state.channelName, "OP 0;" + nick_ + ":1");
        QueueCtcpNotice(kBroadcastChannel, state.BuildGameCtcp("00000"));
        customGameBroadcastEnabled_ = true;
        lastCustomGameBroadcastQueued_ = Clock::now();

        std::cout << "[成功] 已按载入存档房逻辑排队开房包。\n";
        std::cout << "       JOIN " << state.channelName << " " << password << "\n";
        std::cout << "       MODE " << state.channelName << " +klnNs " << password << " " << playerCount << "\n";
        std::cout << "       TOPIC " << state.channelName << " :R8;mo\n";
        std::cout << "       NOTICE " << state.channelName << " :<CTCP>OP 0;" << nick_ << ":1</CTCP>\n";
        std::cout << "       " << state.BuildGameCtcp("00000") << "\n";
    }

    void HandleGameStatusCommand(const std::string& argsRaw) {
        std::string args = Trim(argsRaw);
        if (args.empty() || IEquals(args, "show")) {
            PrintCustomGameStatus();
            return;
        }

        auto parts = Split(args, '|', false);
        if (parts.size() != 4) {
            std::cout << "[失败] 用法：/gamestatus <房间名>|<A,B,C,D,E,F,G,H>|<地图名字>|<模式名>\n";
            std::cout << "       示例：/gamestatus 房间名|A,B,C,D,E,F,G,H|地图名字|模式名\n";
            return;
        }

        CustomGameStatus state;
        {
            std::lock_guard<std::mutex> g(customGameMutex_);
            customGameStatus_.roomName = Trim(parts[0]);
            customGameStatus_.players = NormalizeCustomPlayerList(parts[1]);
            customGameStatus_.mapName = Trim(parts[2]);
            customGameStatus_.gameMode = Trim(parts[3]);

            if (customGameStatus_.roomName.empty() || customGameStatus_.players.empty() ||
                customGameStatus_.mapName.empty() || customGameStatus_.gameMode.empty()) {
                std::cout << "[失败] 房间名、玩家列表、地图名字、模式名都不能为空。\n";
                return;
            }

            state = customGameStatus_;
        }

        QueueCtcpNotice(kBroadcastChannel, state.BuildGameCtcp());
        std::cout << "[成功] 已排队发送自定义房间状态。\n";
        std::cout << "       " << state.BuildGameCtcp() << "\n";
        PrintCustomPlayerLayout(state.players);
    }

    void PrintCustomGameStatus() {
        CustomGameStatus state;
        {
            std::lock_guard<std::mutex> g(customGameMutex_);
            state = customGameStatus_;
        }

        std::cout << "\n========== 自定义 GAME R8 ==========\n";
        std::cout << state.BuildGameCtcp() << "\n";
        std::cout << "频道=" << state.channelName << "\n";
        std::cout << "房间名=" << state.roomName << "\n";
        std::cout << "玩家=" << state.players << "\n";
        std::cout << "地图=" << state.mapName << "\n";
        std::cout << "模式=" << state.gameMode << "\n";
        PrintCustomPlayerLayout(state.players);
        std::cout << "====================================\n\n";
    }

private:
    struct QuerySpec { std::string type; std::string value; };

    static std::string NormalizeCustomGameChannel(std::string channel) {
        channel = Trim(channel);
        if (channel.empty()) return kDefaultCustomGameChannel;
        if (channel[0] != '#') channel = "#" + channel;
        return channel;
    }

    static std::string NormalizeCustomPlayerList(const std::string& playersRaw) {
        std::vector<std::string> players;
        for (auto& p : Split(playersRaw, ',', true)) {
            p = Trim(p);
            if (!p.empty()) players.push_back(p);
        }
        return Join(players, ",");
    }

    static void PrintCustomPlayerLayout(const std::string& playersText) {
        std::vector<std::string> players;
        for (auto& p : Split(playersText, ',', true)) {
            p = Trim(p);
            if (!p.empty()) players.push_back(p);
        }
        while (players.size() < 8) players.emplace_back("");

        std::cout << "       显示位置：\n";
        for (size_t row = 0; row < 4; ++row) {
            std::cout << "       " << players[row] << " " << players[row + 4] << "\n";
        }
    }

    void QueueCtcpNotice(const std::string& target, const std::string& payload) {
        QueueRaw("NOTICE " + target + " :\x01" + payload + "\x01");
    }

    static std::string MakeCustomRoomPassword(const std::string& channelName) {
        std::string seed = channelName + "|" + std::to_string(GetTickCount64());
        std::string password = Fnv6Hex(seed) + Fnv6Hex(seed + "|salt");
        return password.substr(0, 10);
    }

    std::string nick_;
    mutable std::mutex nickMutex_;
    std::string ident_;
    bool invisible_ = false;

    mutable std::mutex sendMutex_;
    std::condition_variable sendCv_;
    std::queue<std::string> sendQueue_;

    mutable std::mutex roomMutex_;
    std::unordered_map<std::string, HostedGameInfo> roomsByKey_;
    std::unordered_map<std::string, std::string> roomKeyByHost_;

    mutable std::mutex identityMutex_;
    std::unordered_map<std::string, IrcIdentity> currentIdentityByNick_;
    std::unordered_map<std::string, IrcIdentity> uniqueIdentitiesByTriple_;

    mutable std::mutex onlineMutex_;
    std::unordered_map<std::string, std::set<std::string>> channelsByNick_;

    mutable std::mutex watchMutex_;
    std::vector<WatchRule> watchRules_;
    std::unordered_set<std::string> watchAlertHistory_;
    int nextWatchId_ = 1;

    mutable std::mutex eventMutex_;
    std::vector<RoomChangeEvent> recentRoomEvents_;
    std::vector<RoomChangeEvent> allRoomEvents_;
    std::vector<RoomChangeEvent> pendingRoomLogEvents_;

    std::unordered_set<std::string> writtenRoomLogLineKeys_;
    std::string loadedRoomLogKeyFilePath_;
    std::unordered_set<std::string> writtenRoomArchiveLineKeys_;
    std::string loadedRoomArchiveKeyFilePath_;
    std::string roomArchiveLogFilePath_ = kDefaultRoomArchiveLogFileName;
    int autoArchivedEventCount_ = 0;

    std::atomic<bool> _roomLogEnabled{ false };
    std::string roomLogFilePath_ = kDefaultRoomLogFileName;
    int roomLogIntervalSeconds_ = 60;
    Clock::time_point lastRoomLogFlush_ = Clock::now();

    mutable std::mutex customGameMutex_;
    CustomGameStatus customGameStatus_;
    std::atomic<bool> customGameBroadcastEnabled_{ false };
    Clock::time_point lastCustomGameBroadcastQueued_ = Clock::now();

    SOCKET sock_ = INVALID_SOCKET;
    mutable std::mutex sockMutex_;
    std::atomic<bool> _connected{ false };
    std::atomic<bool> _registered{ false };
    std::atomic<bool> stop_{ false };
    std::thread networkThread_;
    std::thread sendThread_;
    std::thread maintenanceThread_;
    Clock::time_point lastPingQueued_ = Clock::now();
    Clock::time_point lastWhoQueued_ = Clock::now();

    void RunForever() {
        while (!stop_) {
            try {
                if (ConnectOnce()) {
                    Register();
                    ReceiveLoop();
                }
            }
            catch (...) {
                // silent by default
            }
            _connected = false;
            _registered = false;
            closesocket_safe();
            for (int i = 0; i < 40 && !stop_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    bool ConnectOnce() {
        for (auto& ep : kServers) {
            if (stop_) return false;
            SOCKET s = ConnectSocket(ep.host, ep.port);
            if (s != INVALID_SOCKET) {
                {
                    std::lock_guard<std::mutex> g(sockMutex_);
                    sock_ = s;
                }
                _connected = true;
                return true;
            }
        }
        return false;
    }

    SOCKET ConnectSocket(const std::string& host, int port) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        addrinfo* result = nullptr;
        std::string portStr = std::to_string(port);
        if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &result) != 0) return INVALID_SOCKET;
        SOCKET out = INVALID_SOCKET;
        for (addrinfo* p = result; p; p = p->ai_next) {
            SOCKET s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
            if (s == INVALID_SOCKET) continue;
            if (connect(s, p->ai_addr, (int)p->ai_addrlen) == 0) {
                out = s;
                break;
            }
            closesocket(s);
        }
        freeaddrinfo(result);
        return out;
    }

    void Register() {
        SendRawNow(std::string("USER ") + ident_ + " 0 * :" + kGameVersion + " " + kLocalGame + " CnCNet");    //玩家进入cnc时发送的信息，登记了 机器码 游戏模式 本地游戏 等信息
        SendRawNow(std::string("NICK ") + GetCncId());                                                         //玩家进入cnc注册的昵称
    }

    void ReceiveLoop() {
        std::string pending;
        char buf[8192];
        while (!stop_ && _connected) {
            int n = recv(sock_, buf, sizeof(buf), 0);
            if (n <= 0) break;
            pending.append(buf, buf + n);
            while (true) {
                size_t lf = pending.find('\n');
                if (lf == std::string::npos) break;
                std::string line = TrimEndCR(pending.substr(0, lf));
                pending.erase(0, lf + 1);
                if (!line.empty()) HandleLine(line);
            }
        }
    }

    void HandleLine(const std::string& line) {
        IrcMessage msg = IrcMessage::Parse(line);
        if (msg.command.empty()) return;
        if (IEquals(msg.command, "PING")) {
            std::string token = msg.params.empty() ? "" : msg.params[0];
            SendRawNow("PONG " + token);
            return;
        }
        if (msg.command == "001") {
            _registered = true;     
            std::cout << "[CnCNet] 已成功注册并进入 " << kBroadcastChannel;
            if (!invisible_) {
                std::cout << " 和 " << kChatChannel;
            }
            std::cout << "。invisible=" << (invisible_ ? "是" : "否") << "\n";
            QueueRaw(std::string("JOIN ") + kBroadcastChannel);                          //进入cncnet-mo-games频道（游戏房间频道）
            if (!invisible_) {
                QueueRaw(std::string("JOIN ") + kChatChannel + std::string(" ra1-derp"));    //进入主聊天频道，使用密码 ra1-derp
            }
            QueueWhoRefresh();
            return;
        }
        if (msg.command == "433") {
            std::cout << "[昵称] 昵称已被占用，请换一个昵称。\n";
            return;
        }
        if (msg.command == "353") {
            if (msg.params.size() >= 4) {
                std::string channel = msg.params[2];
                for (auto& raw : SplitWhitespace(msg.params[3])) AddOnlineNick(NormalizeNickToken(raw), channel);
            }
            return;
        }
        if (msg.command == "352") {
            if (msg.params.size() >= 6) {
                std::string channel = msg.params[1];
                std::string ident = msg.params[2];
                std::string host = msg.params[3];
                std::string nick = msg.params[5];
                RecordIdentity(nick, ident, host, "WHO " + channel);
                AddOnlineNick(nick, channel);
            }
            return;
        }
        if (IEquals(msg.command, "JOIN")) {
            RecordIdentityFromPrefix(msg.prefix, "JOIN");
            if (!msg.params.empty()) AddOnlineNick(ExtractNickFromPrefix(msg.prefix), msg.params[0]);
            return;
        }
        if (IEquals(msg.command, "PART")) {
            RecordIdentityFromPrefix(msg.prefix, "PART");
            std::string who = ExtractNickFromPrefix(msg.prefix);
            if (!msg.params.empty()) RemoveOnlineNickFromChannel(who, msg.params[0]);
            RemoveRoomIfHostLeft(who);
            return;
        }
        if (IEquals(msg.command, "QUIT")) {
            RecordIdentityFromPrefix(msg.prefix, "QUIT");
            std::string who = ExtractNickFromPrefix(msg.prefix);
            RemoveOnlineNickAll(who);
            RemoveRoomIfHostLeft(who);
            return;
        }
        if (IEquals(msg.command, "KICK")) {
            RecordIdentityFromPrefix(msg.prefix, "KICK");
            if (msg.params.size() >= 2) {
                std::string channel = msg.params[0];
                std::string kicked = NormalizeNickToken(msg.params[1]);
                RemoveOnlineNickFromChannel(kicked, channel);
                RemoveRoomIfHostLeft(kicked);
            }
            return;
        }
        if (IEquals(msg.command, "NICK")) {                                                                  //这个命令可以动态更换昵称，但前提是没登录聊天频道
            std::string oldNick = ExtractNickFromPrefix(msg.prefix);
            if (!msg.params.empty()) {
                if (IEquals(oldNick, GetCncId())) {
                    SetCncId(msg.params[0]);
                }
                RenameOnlineNick(oldNick, msg.params[0]);
            }
            return;
        }
        if (IEquals(msg.command, "PRIVMSG") || IEquals(msg.command, "NOTICE")) {
            RecordIdentityFromPrefix(msg.prefix, msg.command);
            HandlePrivmsgOrNotice(msg);
            return;
        }
    }

    void HandlePrivmsgOrNotice(const IrcMessage& msg) {
        if (msg.params.size() < 2) return;
        std::string target = msg.params[0];
        std::string text = msg.params[1];
        if (text.size() >= 2 && text.front() == '\x01' && text.back() == '\x01') {
            std::string ctcp = text.substr(1, text.size() - 2);
            if (IEquals(target, kBroadcastChannel) && ctcp.rfind("GAME ", 0) == 0) {
                HandleGameBroadcast(ExtractNickFromPrefix(msg.prefix), ctcp);
            }
        }
    }

    void HandleGameBroadcast(const std::string& hostName, const std::string& ctcp) {
        auto parsed = HostedGameInfo::TryParseGameR8(hostName, ctcp);
        if (!parsed) return;
        HostedGameInfo game = *parsed;
        std::string key = game.RoomKey();

        if (game.RemoveFromList()) {
            std::optional<HostedGameInfo> old;
            {
                std::lock_guard<std::mutex> g(roomMutex_);
                auto it = roomsByKey_.find(key);
                if (it != roomsByKey_.end()) { old = it->second; roomsByKey_.erase(it); }
                roomKeyByHost_.erase(ToLower(hostName));
            }
            if (old) AddRoomEvent("ROOM_REMOVED", "", *old, "GAME_REMOVE", "房间消失");
            return;
        }

        std::optional<HostedGameInfo> old;
        {
            std::lock_guard<std::mutex> g(roomMutex_);
            auto it = roomsByKey_.find(key);
            if (it != roomsByKey_.end()) old = it->second;
            roomsByKey_[key] = game;
            roomKeyByHost_[ToLower(hostName)] = key;
        }

        if (!old) {
            AddRoomEvent("ROOM_CREATED", "", game, "GAME_R8", "房间首次出现");
            for (auto& p : game.players) {
                AddRoomEvent("PLAYER_ENTERED", p, game, "GAME_R8", "玩家进入房间");
                CheckWatchAlert(p, game);
            }
            return;
        }

        std::string diff = BuildSettingsDiff(*old, game);
        if (!diff.empty()) AddRoomEvent("ROOM_UPDATED", "", game, "GAME_R8", "房间设置变更 | 变化=" + diff);

        std::set<std::string> oldPlayers, newPlayers;
        for (auto& p : old->players) oldPlayers.insert(ToLower(p));
        for (auto& p : game.players) newPlayers.insert(ToLower(p));
        for (auto& p : game.players) {
            if (!oldPlayers.count(ToLower(p))) {
                AddRoomEvent("PLAYER_ENTERED", p, game, "GAME_R8", "玩家进入房间");
                CheckWatchAlert(p, game);
            }
        }
        for (auto& p : old->players) {
            if (!newPlayers.count(ToLower(p))) AddRoomEvent("PLAYER_LEFT", p, game, "GAME_R8", "玩家退出房间");
        }
    }

    std::string BuildSettingsDiff(const HostedGameInfo& a, const HostedGameInfo& b) {
        std::vector<std::string> d;
        auto add = [&](const std::string& name, const std::string& x, const std::string& y) {
            if (x != y) d.push_back(name + ": " + x + " -> " + y);
            };
        add("房间名", a.roomName, b.roomName);
        add("地图", a.mapName, b.mapName);
        add("模式", a.gameMode, b.gameMode);
        add("标志", a.flags, b.flags);
        add("版本", a.gameVersion, b.gameVersion);
        add("最大玩家数", std::to_string(a.maxPlayers), std::to_string(b.maxPlayers));
        add("隧道服", a.tunnelHost + ":" + std::to_string(a.tunnelPort), b.tunnelHost + ":" + std::to_string(b.tunnelPort));
        return Join(d, "; ");
    }

    void AddRoomEvent(const std::string& type, const std::string& playerNick, const HostedGameInfo& room, const std::string& source, const std::string& details) {
        auto p = playerNick.empty() ? std::optional<IrcIdentity>() : FindIdentity(playerNick);
        auto h = FindIdentity(room.hostName);
        RoomChangeEvent e;
        e.timestampUtc = NowUtcString();
        e.eventType = type;
        e.playerNick = playerNick;
        e.playerMachine = p ? p->ident : "";
        e.playerIPv4 = p ? p->ipv4 : "";
        e.playerHostRaw = p ? p->hostRaw : "";
        e.roomName = room.roomName;
        e.roomChannel = room.channelName;
        e.roomHostNick = room.hostName;
        e.roomHostMachine = h ? h->ident : "";
        e.roomHostIPv4 = h ? h->ipv4 : "";
        e.roomHostRaw = h ? h->hostRaw : "";
        e.map = room.mapName;
        e.mode = room.gameMode;
        e.players = Join(room.players, ", ");
        e.source = source;
        e.details = details;
        {
            std::lock_guard<std::mutex> g(eventMutex_);
            recentRoomEvents_.push_back(e);
            if (recentRoomEvents_.size() > 1000) recentRoomEvents_.erase(recentRoomEvents_.begin(), recentRoomEvents_.begin() + (recentRoomEvents_.size() - 1000));
            allRoomEvents_.push_back(e);
            if (_roomLogEnabled) pendingRoomLogEvents_.push_back(e);
        }
    }

    void CheckWatchAlert(const std::string& playerNick, const HostedGameInfo& room) {
        auto id = FindIdentity(playerNick);
        std::vector<WatchRule> rules;
        {
            std::lock_guard<std::mutex> g(watchMutex_);
            rules = watchRules_;
        }
        for (auto& w : rules) {
            bool hit = false;
            if (w.type == "nick" && IEquals(playerNick, w.value)) hit = true;
            if (id && w.type == "machine" && IEquals(id->ident, w.value)) hit = true;
            if (id && w.type == "ip" && IEquals(id->ipv4, w.value)) hit = true;
            if (!hit) continue;
            std::string alertKey = std::to_string(w.id) + "|" + room.channelName + "|" + playerNick;
            {
                std::lock_guard<std::mutex> g(watchMutex_);
                if (!watchAlertHistory_.insert(alertKey).second) continue;
            }
            std::cout << "[标记提示] 玩家进入房间: 规则=" << w.id << " 类型=" << w.type << " 值=" << w.value
                << " 备注=" << w.note << " | 玩家=" << playerNick
                << " 机器码=" << (id ? id->ident : "") << " IPv4=" << (id ? id->ipv4 : "")
                << " | 房间=" << room.roomName << " 频道=" << room.channelName
                << " 房主=" << room.hostName << "\n";
        }
    }

    void RemoveRoomIfHostLeft(const std::string& host) {
        std::optional<HostedGameInfo> old;
        {
            std::lock_guard<std::mutex> g(roomMutex_);
            auto hit = roomKeyByHost_.find(ToLower(host));
            if (hit != roomKeyByHost_.end()) {
                auto it = roomsByKey_.find(hit->second);
                if (it != roomsByKey_.end()) { old = it->second; roomsByKey_.erase(it); }
                roomKeyByHost_.erase(hit);
            }
        }
        if (old) AddRoomEvent("ROOM_REMOVED", "", *old, "HOST_LEFT", "房主离开频道，房间消失");
    }

    void RecordIdentityFromPrefix(const std::string& prefix, const std::string& source) {
        size_t bang = prefix.find('!');
        size_t at = prefix.find('@');
        if (bang == std::string::npos || at == std::string::npos || at <= bang + 1) return;
        std::string nick = prefix.substr(0, bang);
        std::string ident = prefix.substr(bang + 1, at - bang - 1);
        std::string host = prefix.substr(at + 1);
        RecordIdentity(nick, ident, host, source);
    }

    void RecordIdentity(std::string nick, std::string ident, std::string hostRaw, const std::string& source) {
        nick = NormalizeNickToken(nick);
        if (nick.empty()) return;
        std::string ipv4 = ExtractIPv4FromHost(hostRaw);
        std::string now = NowUtcString();
        IrcIdentity id;
        id.nick = nick; id.ident = ident; id.ipv4 = ipv4; id.hostRaw = hostRaw; id.firstSeenUtc = now; id.lastSeenUtc = now; id.lastSource = source;
        {
            std::lock_guard<std::mutex> g(identityMutex_);
            auto cur = currentIdentityByNick_.find(ToLower(nick));
            if (cur != currentIdentityByNick_.end()) {
                id.firstSeenUtc = cur->second.firstSeenUtc;
            }
            currentIdentityByNick_[ToLower(nick)] = id;
            std::string key = id.TripleKey();
            auto u = uniqueIdentitiesByTriple_.find(key);
            if (u == uniqueIdentitiesByTriple_.end()) uniqueIdentitiesByTriple_[key] = id;
            else { u->second.lastSeenUtc = now; u->second.lastSource = source; }
        }
    }

    std::optional<IrcIdentity> FindIdentity(const std::string& nick) const {
        std::lock_guard<std::mutex> g(identityMutex_);
        auto it = currentIdentityByNick_.find(ToLower(NormalizeNickToken(nick)));
        if (it == currentIdentityByNick_.end()) return std::nullopt;
        return it->second;
    }

    void AddOnlineNick(const std::string& nickRaw, const std::string& channel) {
        std::string nick = NormalizeNickToken(nickRaw);
        if (nick.empty()) return;
        std::lock_guard<std::mutex> g(onlineMutex_);
        channelsByNick_[ToLower(nick)].insert(channel.empty() ? "?" : channel);
    }
    void RemoveOnlineNickFromChannel(const std::string& nickRaw, const std::string& channel) {
        std::string key = ToLower(NormalizeNickToken(nickRaw));
        std::lock_guard<std::mutex> g(onlineMutex_);
        auto it = channelsByNick_.find(key);
        if (it == channelsByNick_.end()) return;
        if (!channel.empty()) it->second.erase(channel);
        if (it->second.empty() || channel.empty()) channelsByNick_.erase(it);
    }
    void RemoveOnlineNickAll(const std::string& nickRaw) {
        std::lock_guard<std::mutex> g(onlineMutex_);
        channelsByNick_.erase(ToLower(NormalizeNickToken(nickRaw)));
    }
    void RenameOnlineNick(const std::string& oldNickRaw, const std::string& newNickRaw) {
        std::string oldKey = ToLower(NormalizeNickToken(oldNickRaw));
        std::string newKey = ToLower(NormalizeNickToken(newNickRaw));
        if (oldKey.empty() || newKey.empty()) return;
        std::lock_guard<std::mutex> g(onlineMutex_);
        auto it = channelsByNick_.find(oldKey);
        if (it == channelsByNick_.end()) return;
        auto channels = it->second;
        channelsByNick_.erase(it);
        channelsByNick_[newKey].insert(channels.begin(), channels.end());
    }
    std::vector<std::string> GetOnlineChannels(const std::string& nick) const {
        std::lock_guard<std::mutex> g(onlineMutex_);
        auto it = channelsByNick_.find(ToLower(NormalizeNickToken(nick)));
        if (it == channelsByNick_.end()) return {};
        return std::vector<std::string>(it->second.begin(), it->second.end());
    }

    std::vector<IrcIdentity> FindOnlineIdentities(const QuerySpec& q) const {
        std::vector<std::string> onlineKeys;
        {
            std::lock_guard<std::mutex> g(onlineMutex_);
            for (auto& kv : channelsByNick_) onlineKeys.push_back(kv.first);
        }
        std::vector<IrcIdentity> out;
        for (auto& key : onlineKeys) {
            auto id = FindIdentity(key);
            if (!id) continue;
            if (MatchesIdentity(q, *id)) out.push_back(*id);
        }
        return out;
    }

    bool MatchesIdentity(const QuerySpec& q, const IrcIdentity& id) const {
        if (q.type == "nick") return IEquals(id.nick, q.value);
        if (q.type == "machine") return IEquals(id.ident, q.value);
        if (q.type == "ip") return IEquals(id.ipv4, q.value);
        return IEquals(id.nick, q.value) || IEquals(id.ident, q.value) || IEquals(id.ipv4, q.value);
    }

    QuerySpec ParseQuery(const std::string& argsRaw) const {
        auto p = SplitWhitespace(argsRaw);
        QuerySpec q;
        if (p.empty()) return q;
        std::string first = ToLower(p[0]);
        if ((first == "nick" || first == "id" || first == "machine" || first == "ip" || first == "room" || first == "channel") && p.size() >= 2) {
            q.type = first == "id" ? "nick" : first;
            q.value = p[1];
            if ((q.type == "room" || q.type == "channel") && p.size() > 2) {
                std::vector<std::string> rest(p.begin() + 1, p.end());
                q.value = Join(rest, " ");
            }
        }
        else {
            q.value = p[0];
            if (IsIPv4Like(q.value)) q.type = "ip";
            else if (ContainsI(q.value, "MO.")) q.type = "machine";
            else if (!q.value.empty() && q.value[0] == '#') q.type = "channel";
            else q.type = "auto";
        }
        return q;
    }

    std::vector<HostedGameInfo> FindCurrentRoomsByPlayerNick(const std::string& nick) const {
        std::vector<HostedGameInfo> out;
        std::lock_guard<std::mutex> g(roomMutex_);
        for (auto& kv : roomsByKey_) {
            auto& r = kv.second;
            if (IEquals(r.hostName, nick)) { out.push_back(r); continue; }
            for (auto& p : r.players) if (IEquals(p, nick)) { out.push_back(r); break; }
        }
        return out;
    }

    std::vector<HostedGameInfo> FindCurrentRoomsByQuery(const QuerySpec& q) const {
        std::vector<HostedGameInfo> out;
        std::vector<HostedGameInfo> rooms;
        { std::lock_guard<std::mutex> g(roomMutex_); for (auto& kv : roomsByKey_) rooms.push_back(kv.second); }
        for (auto& r : rooms) {
            bool hit = false;
            if (q.type == "room") hit = ContainsI(r.roomName, q.value);
            else if (q.type == "channel") hit = ContainsI(r.channelName, q.value);
            else {
                std::vector<std::string> nicks = r.players; nicks.push_back(r.hostName);
                for (auto& n : nicks) {
                    if (q.type == "nick" || q.type == "auto") { if (IEquals(n, q.value)) hit = true; }
                    auto id = FindIdentity(n);
                    if (id && (q.type == "machine" || q.type == "auto") && IEquals(id->ident, q.value)) hit = true;
                    if (id && (q.type == "ip" || q.type == "auto") && IEquals(id->ipv4, q.value)) hit = true;
                }
            }
            if (hit) out.push_back(r);
        }
        return out;
    }

    bool MatchesHost(const QuerySpec& q, const RoomChangeEvent& e) const {
        if (q.type == "nick" || q.type == "auto") if (IEquals(e.roomHostNick, q.value)) return true;
        if (q.type == "machine" || q.type == "auto") if (IEquals(e.roomHostMachine, q.value)) return true;
        if (q.type == "ip" || q.type == "auto") if (IEquals(e.roomHostIPv4, q.value)) return true;
        return false;
    }

    bool MatchesRoomInfo(const QuerySpec& q, const RoomChangeEvent& e) const {
        if (q.type == "room") return ContainsI(e.roomName, q.value);
        if (q.type == "channel") return ContainsI(e.roomChannel, q.value);
        if (q.type == "nick" || q.type == "auto") if (IEquals(e.playerNick, q.value) || IEquals(e.roomHostNick, q.value) || ContainsI(e.players, q.value)) return true;
        if (q.type == "machine" || q.type == "auto") if (IEquals(e.playerMachine, q.value) || IEquals(e.roomHostMachine, q.value)) return true;
        if (q.type == "ip" || q.type == "auto") if (IEquals(e.playerIPv4, q.value) || IEquals(e.roomHostIPv4, q.value)) return true;
        return false;
    }

    void PrintOneRoom(const HostedGameInfo& r, const std::string& prefix) const {
        auto host = FindIdentity(r.hostName);
        std::cout << prefix << "房间=" << r.roomName << " | 频道=" << r.channelName << " | 房主=" << r.hostName
            << " 机器码=" << (host ? host->ident : "") << " IPv4=" << (host ? host->ipv4 : "")
            << " | 玩家数=" << r.players.size() << "/" << r.maxPlayers
            << " | 地图=" << r.mapName << " | 模式=" << r.gameMode << " | 标志=" << r.flags << "\n";
        std::cout << prefix << "玩家=" << Join(r.players, ", ") << "\n";
    }

    std::vector<RoomChangeEvent> LoadAllRoomEventsForQueries() const {
        std::vector<RoomChangeEvent> out;
        std::unordered_set<std::string> seen;
        {
            std::lock_guard<std::mutex> g(eventMutex_);
            for (auto& e : allRoomEvents_) if (seen.insert(e.ToTsv()).second) out.push_back(e);
        }
        for (auto& file : KnownLogFiles()) {
            for (auto& line : ReadAllLines(file)) {
                if (!seen.insert(line).second) continue;
                auto e = RoomChangeEvent::FromTsv(line);
                if (e) out.push_back(*e);
            }
        }
        return out;
    }

    std::vector<std::string> KnownLogFiles() const {
        std::set<std::string> files;
        files.insert(roomLogFilePath_);
        files.insert(roomArchiveLogFilePath_);
        files.insert(kDefaultRoomLogFileName);
        files.insert(kDefaultRoomArchiveLogFileName);
        try {
            for (auto& p : fs::directory_iterator(fs::current_path())) {
                if (!p.is_regular_file()) continue;
                std::string name = p.path().filename().string();
                if (StartsWithI(name, "cncnet_") && p.path().extension() == ".log") files.insert(p.path().string());
                if (StartsWithI(name, "roomhistory_") && p.path().extension() == ".log") files.insert(p.path().string());
            }
        }
        catch (...) {}
        return std::vector<std::string>(files.begin(), files.end());
    }

    void LoadWrittenRoomLogKeys() {
        if (loadedRoomLogKeyFilePath_ == roomLogFilePath_) return;
        writtenRoomLogLineKeys_.clear();
        for (auto& l : ReadAllLines(roomLogFilePath_)) writtenRoomLogLineKeys_.insert(l);
        loadedRoomLogKeyFilePath_ = roomLogFilePath_;
    }

    void AutoArchiveIfNeeded() {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> g(eventMutex_);
            if ((int)allRoomEvents_.size() <= kAutoArchiveHistoryEventLimit) return;
            int moveCount = (int)allRoomEvents_.size() - kAutoArchiveHistoryEventKeep;
            if (moveCount <= 0) return;
            for (int i = 0; i < moveCount; ++i) lines.push_back(allRoomEvents_[i].ToTsv());
            allRoomEvents_.erase(allRoomEvents_.begin(), allRoomEvents_.begin() + moveCount);
            autoArchivedEventCount_ += moveCount;
        }
        if (loadedRoomArchiveKeyFilePath_ != roomArchiveLogFilePath_) {
            writtenRoomArchiveLineKeys_.clear();
            for (auto& l : ReadAllLines(roomArchiveLogFilePath_)) writtenRoomArchiveLineKeys_.insert(l);
            loadedRoomArchiveKeyFilePath_ = roomArchiveLogFilePath_;
        }
        AppendUniqueLines(roomArchiveLogFilePath_, lines, writtenRoomArchiveLineKeys_);
    }

    static int ParseOptionalInt(const std::string& s, int def) {
        try { if (!Trim(s).empty()) return std::stoi(Trim(s)); }
        catch (...) {}
        return def;
    }

    static std::string SanitizeFileToken(std::string s) {
        for (char& c : s) {
            if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.')) c = '_';
        }
        return s;
    }

    void SendLoop() {
        while (!stop_) {
            std::string line;
            {
                std::unique_lock<std::mutex> lk(sendMutex_);
                sendCv_.wait_for(lk, std::chrono::milliseconds(200), [&] { return stop_ || !sendQueue_.empty(); });
                if (stop_) break;
                if (sendQueue_.empty()) continue;
                line = sendQueue_.front(); sendQueue_.pop();
            }
            if (_connected) {
                SendRawNow(line);
                std::this_thread::sleep_for(std::chrono::milliseconds(900));
            }
        }
    }

    void MaintenanceLoop() {
        while (!stop_) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            if (_registered) {
                auto now = Clock::now();
                if (now - lastPingQueued_ > std::chrono::seconds(60)) {
                    QueueRaw("PING LAG" + std::to_string(100000 + (GetTickCount() % 899999)));
                    lastPingQueued_ = now;
                }
                if (now - lastWhoQueued_ > std::chrono::seconds(180)) QueueWhoRefresh();
                if (customGameBroadcastEnabled_ &&
                    now - lastCustomGameBroadcastQueued_ > std::chrono::seconds(kCustomGameBroadcastIntervalSeconds)) {
                    CustomGameStatus state;
                    {
                        std::lock_guard<std::mutex> g(customGameMutex_);
                        state = customGameStatus_;
                    }
                    QueueCtcpNotice(kBroadcastChannel, state.BuildGameCtcp());
                    lastCustomGameBroadcastQueued_ = now;
                }
            }
            if (_roomLogEnabled && Clock::now() - lastRoomLogFlush_ > std::chrono::seconds(roomLogIntervalSeconds_)) {
                FlushRoomLog(false);
                lastRoomLogFlush_ = Clock::now();
            }
            AutoArchiveIfNeeded();
        }
    }

    void SendRawNow(const std::string& line) {
        std::string data = line + "\r\n";
        std::lock_guard<std::mutex> g(sockMutex_);
        if (sock_ == INVALID_SOCKET) return;
        int r = send(sock_, data.data(), (int)data.size(), 0);
        if (r == SOCKET_ERROR) {
            _connected = false;
            closesocket_safe_locked();
        }
    }

    void closesocket_safe() {
        std::lock_guard<std::mutex> g(sockMutex_);
        closesocket_safe_locked();
    }
    void closesocket_safe_locked() {
        if (sock_ != INVALID_SOCKET) {
            shutdown(sock_, SD_BOTH);
            closesocket(sock_);
            sock_ = INVALID_SOCKET;
        }
    }
};


CncNetIrcClient::CncNetIrcClient(std::string nick, std::string ident, bool invisible)
    : impl_(std::make_unique<Impl>(std::move(nick), std::move(ident), invisible)) {
}

CncNetIrcClient::~CncNetIrcClient() = default;

void CncNetIrcClient::Start() {
    impl_->Start();
}

void CncNetIrcClient::Stop() {
    impl_->Stop();
}

bool CncNetIrcClient::IsStopping() const {
    return impl_->IsStopping();
}

void CncNetIrcClient::ProcessCommand(const std::string& rawLine) {
    impl_->ProcessCommand(rawLine);
}

std::string CncNetIrcClient::GetCncId() const {
    return impl_->GetCncId();
}

std::string CncNetIrcClient::SetCncId(std::string nick) {
    return impl_->SetCncId(std::move(nick));
}

} // namespace cncnet
