#pragma once

#include <memory>
#include <string>

namespace cncnet {

extern const char* const kGameVersion;
extern const char* const kLocalGame;
extern const char* const kIdentityCsvFileName;
extern const char* const kDefaultRoomArchiveLogFileName;

bool InitializeNetworking(std::string& errorMessage);
void CleanupNetworking();

/// <summary>
/// 随机昵称
/// </summary>
/// <returns></returns>
std::string MakeRandomNick();

std::string SanitizeNick(std::string nick);

std::string DefaultIdentForNick(const std::string& nick);

bool IsQuitCommand(const std::string& line);

class CncNetIrcClient {
public:

    /// <summary>
	/// 使用nick作为昵称，ident作为机器码，初始化IRC客户端实例
    /// </summary>
    /// <param name="昵称"></param>
    /// <param name="机器码"></param>
    CncNetIrcClient(std::string nick, std::string ident, bool invisible = false);


    ~CncNetIrcClient();

    CncNetIrcClient(const CncNetIrcClient&) = delete;

    CncNetIrcClient& operator=(const CncNetIrcClient&) = delete;

    /// <summary>
    /// 开启IRC客户端，进入cnc服务器
    /// </summary>
    void Start();

    /// <summary>
	/// 关闭IRC客户端，离开cnc服务器
    /// </summary>
    void Stop();

    bool IsStopping() const;

    /// <summary>
    /// 处理用户输入的命令
    /// </summary>
    /// <param name="输入的命令行字符串"></param>
    void ProcessCommand(const std::string& rawLine);

    std::string GetCncId() const;

    std::string SetCncId(std::string nick);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cncnet
