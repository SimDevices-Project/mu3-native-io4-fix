# MU3 原生 IO4 识别修复

SDDT 1.50 的 `amdaemon.exe` 先收集 Windows 枚举到的前 32 条 HID 路径，再从里面找 IO4 手台。手台排在第 33 项或更后时，Windows 能看到设备，游戏却可能找不到它。

本 DLL 在原生 IO4 枚举时优先保留 `VID_0CA3&PID_0021`，同组按 Windows 枚举顺序排列。接口号（`MI`）和集合号（`COL`）可以不同，也可以省略，因此使用相同 VID/PID 的第三方手台也能进入候选。剩余位置保留其他 SEGA 候选，最终由游戏原有的板型和协议检查决定是否识别。

## 安装

适用于 SDDT 1.50 原版 `amdaemon.exe`（x64）。SimGEKI 选原始 IO4 模式（固件模式 1），Segatools 的 `segatools.ini` 在 `[io4]` 下配置 `enable=0`。

1. 退出游戏，从 [Release](https://github.com/SimDevices-Project/mu3-native-io4-fix/releases/latest) 下载 `mu3-native-io4-fix.dll`，放到游戏目录，与 `mu3hook.dll` 同级。
2. 打开平时使用的启动批处理（例如 `start.bat`）。找到启动 **`amdaemon.exe`** 的那一行，在 `-k mu3hook.dll` 后加上 `-k mu3-native-io4-fix.dll`。原包改好后如下：

   ```bat
   start "AM Daemon" inject -d -k mu3hook.dll -k mu3-native-io4-fix.dll amdaemon.exe -f -c config_common.json config_server.json config_client.json
   ```

3. 用原来的批处理启动。若使用其他启动器，保留它已有的参数，只给 `amdaemon.exe` 增加上述 `-k` 参数。

游戏 EXE 保持原版。卸载时退出游戏，删除新增的 `-k mu3-native-io4-fix.dll` 参数和 DLL 即可。

**从 v0.1.0 升级。** 曾用旧版 PowerShell 补丁安装过的客户，先退出游戏，在旧发行包中运行下面的命令，用原有备份还原 EXE，然后按上面步骤安装 DLL。将示例目录换成自己的游戏目录。

```powershell
.\IO4Fix.ps1 -Action Restore -GameDirectory "D:\Games\SDDT\package"
```

## 版本与诊断

支持的原版 `amdaemon.exe` 的 SHA-256 为 `962c76331306d0839afd40808ea99d83e651d39c4708c448ade0c77e8bc0a1b0`。

在 `inject -d` 的调试输出中，`[mu3-native-io4] loaded; waiting for native IO4 discovery` 表示 DLL 已加载。`[mu3-native-io4] native IO4 discovery active` 表示原生 IO4 枚举修复已启用。手台还需由 Windows 正常枚举，并完成游戏原有的板型检查与握手。

## 开发与测试

在 Windows 上使用 Python 3 和 x64 MinGW-w64 编译。下面的第一条命令生成 `dist\mu3-native-io4-fix.dll`。C 回归测试使用可控的 HID 列表验证优先级、移除中的设备和 32 项边界。集成测试需要自备上述原版游戏文件，使用 Unicorn 执行游戏和发行 DLL 的枚举代码。

```powershell
py -3 tools\build_dll.py
gcc -std=c11 -O2 -Wall -Wextra -Werror tests\test_io4_paths.c native\io4_paths.c -o dist\test_io4_paths.exe
.\dist\test_io4_paths.exe
py -3 -m pip install unicorn==2.1.4 pefile==2024.8.26
py -3 tests\test_dll_collector.py "D:\Games\SDDT\package\amdaemon.exe"
```
