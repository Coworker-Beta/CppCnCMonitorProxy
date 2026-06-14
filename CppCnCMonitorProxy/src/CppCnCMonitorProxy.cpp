#define NOMINMAX
#include <windows.h>

#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "cncnet/CncNetIrcClient.h"

namespace fs = std::filesystem;

static std::vector<std::string> SplitWhitespace(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream iss(text);
    std::string item;
    while (iss >> item) out.push_back(item);
    return out;
}

static std::string ToLowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

static void PrintLocalHelp() {
    std::cout << "\n本地命令：\n"
        << "  /cncnet                         使用随机玩家ID和随机机器码进入 CnCNet\n"
        << "  /cncnet <nick>                  使用指定玩家ID进入 CnCNet\n"
        << "  /cncnet <nick> <ident>          使用指定玩家ID和机器码进入 CnCNet\n"
        << "  /cncnet <nick> <ident> <invisible>  只进入 #cncnet-mo-games，不进入 #cncnet-mo\n"
        << "  /help                           显示本地命令；进入后也可查看 CnCNet 命令\n"
        << "  /quit                           退出程序\n\n";
}

static bool StartsWithCncNetCommand(const std::string& line) {
    return line == "/cncnet" || line.rfind("/cncnet ", 0) == 0;
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    std::cout << R"(欢迎使用 CnCNet Mental Omega IRC C++ 客户端！
↓↓↓↓↓↓↓↓进QQ群获取免费更新！↓↓↓↓↓↓↓↓

  __      ___    ___     __     ___    ___   _____  _____  _____   ___  
 /_ |    / _ \  / _ \   /_ |   / _ \  |__ \ |____ ||___  ||___ /  / _ \ 
  | |   | | | || (_) |   | |  | (_) |    ) |    / /   / /   |_ \ | (_) |
  | |   | | | | \__, |   | |   \__, |   / /    / /   / /   ___) | \__, |
  | |   | |_| |   / /    | |     / /   / /_   / /   / /   |__ <    / / 
  |_|    \___/   /_/     |_|    /_/   |____| /_/   /_/    ___) |  /_/  

QQ群：1081837739

↑↑↑↑↑↑↑↑进QQ群获取免费更新↑↑↑↑↑↑↑↑

)";

    std::cout << "客户端已启动，但尚未进入 CnCNet。输入 /cncnet 后再连接。\n";
    PrintLocalHelp();
    std::cout << "玩家ID——机器码——IP4 CSV文件存放路径: " << fs::absolute(cncnet::kIdentityCsvFileName).string() << "\n";
    std::cout << "房间日志默认关闭。进入后输入 /roomlog on 可以启用。\n";
    std::cout << "历史房间日志路径: " << fs::absolute(cncnet::kDefaultRoomArchiveLogFileName).string() << "\n\n";

    std::unique_ptr<cncnet::CncNetIrcClient> ircClient;
    bool networkingInitialized = false;

    std::string line;
    while (std::getline(std::cin, line)) {
        if (cncnet::IsQuitCommand(line)) break;

        if (!ircClient) {
            if (line == "/help") {
                PrintLocalHelp();
                continue;
            }
            if (!StartsWithCncNetCommand(line)) {
                std::cout << "尚未进入 CnCNet。请输入 /cncnet、/cncnet <nick> 或 /help。\n";
                continue;
            }

            auto args = SplitWhitespace(line);
            if (args.size() > 4) {
                std::cout << "用法: /cncnet [nick] [ident] [invisible]\n";
                continue;
            }

            const bool invisible = args.size() >= 4 && ToLowerAscii(args[3]) == "invisible";
            if (args.size() >= 4 && !invisible) {
                std::cout << "用法: /cncnet <nick> <ident> <invisible>\n";
                continue;
            }

            std::string nick = args.size() >= 2 ? args[1] : (argc >= 2 ? argv[1] : cncnet::MakeRandomNick());
            nick = cncnet::SanitizeNick(nick);
            std::string ident = args.size() >= 3 ? args[2] : (argc >= 3 ? argv[2] : cncnet::DefaultIdentForNick(nick));

            if (!networkingInitialized) {
                std::string networkError;
                if (!cncnet::InitializeNetworking(networkError)) {
                    std::cerr << networkError << "\n";
                    return 1;
                }
                networkingInitialized = true;
            }

            std::cout << "正在进入 CnCNet。玩家ID=" << nick
                << "  机器码=" << ident
                << "  游戏版本=" << cncnet::kGameVersion
                << "  游戏标识=" << cncnet::kLocalGame
                << "  invisible=" << (invisible ? "是" : "否") << "\n";
            ircClient = std::make_unique<cncnet::CncNetIrcClient>(nick, ident, invisible);
            ircClient->Start();
            continue;
        }

        ircClient->ProcessCommand(line);
        if (ircClient->IsStopping()) break;
    }

    if (ircClient) {
        ircClient->Stop();
    }
    if (networkingInitialized) {
        cncnet::CleanupNetworking();
    }
    return 0;
}
