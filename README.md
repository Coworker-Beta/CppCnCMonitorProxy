# CppCnCMonitorProxy

CppCnCMonitorProxy 是一个面向 CnCNet / GameSurge IRC 的 Mental Omega 大厅辅助客户端。

程序启动后默认不会连接 CnCNet。只有在你输入 `/cncnet` 命令后，程序才会进入大厅。

## 主要功能

- 查看当前缓存的房间列表
- 查询玩家在线状态和所在房间
- 记录并查询房间变化历史
- 按玩家 ID、机器码或 IPv4 查询信息
- 标记关注对象，并在其进入房间时提示
- 按 GAME R8 模板广播自定义房间状态

## 项目结构

```text
CppCnCMonitorProxy.sln
CppCnCMonitorProxy/
  CppCnCMonitorProxy.vcxproj
  CppCnCMonitorProxy.vcxproj.filters
  使用说明.txt
  include/
  src/
```

## 编译环境

- Visual Studio 2022
- MSVC v143
- Windows SDK 10.0
- C++20

工程默认链接：

- `Ws2_32.lib`
- `Advapi32.lib`

## 启动方式

运行程序后，可先输入：

```text
/help
```

退出程序：

```text
/quit
```

## 进入 CnCNet

必须手动输入 `/cncnet` 命令后才会连接 CnCNet。

```text
/cncnet
/cncnet <nick>
/cncnet <nick> <ident>
/cncnet <nick> <ident> <invisible>
```

示例：

```text
/cncnet
/cncnet MyNick
/cncnet MyNick MO.114514
/cncnet MyNick MO.114514 invisible
```

`invisible` 模式只进入 `#cncnet-mo-games` 游戏房间频道，不进入 `#cncnet-mo` 公共聊天频道。

成功注册后会看到类似输出：

```text
[CnCNet] 已成功注册并进入 #cncnet-mo-games。invisible=是
```

## 常用命令

```text
/rooms
/ids
/changes [n]
/online <value>
/where <value>
/find <value>
/hosthistory <value>
/roominfo <value>
/roomfind <value>
```

## 房间广播

```text
/openroom [channel]
/hostroom [channel]
/gamestatus <房间名>|<A,B,C,D,E,F,G,H>|<地图名字>|<模式名>
/gamestatus show
```

## 标记提醒

```text
/watch nick <name> [note]
/watch machine <code> [note]
/watch ip <ipv4> [note]
/watch list
/watch remove <id>
/watch clear
```

## 房间日志

默认不自动写入房间日志。

```text
/roomlog status
/roomlog on
/roomlog off
/roomlog interval <seconds>
/roomlog file <path>
/roomlog flush
/roomhistory <channel> <host> [file]
```

## 其他命令

```text
/saveids
/who
/msg <text>
/raw <IRC command>
/status
/quit
```

`/raw` 会直接发送 IRC 原始命令，建议只在了解 IRC 协议时使用。

## 运行时文件

程序运行时可能生成：

- `cncnet_identities.csv`
- `cncnet_room_changes.log`
- `cncnet_room_history_archive.log`

如不希望保留历史记录，可在退出程序后删除这些文件。
