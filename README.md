# MU3 原生 IO4 识别修复

这个 Windows Mod 修复《音击》在 HID 接口较多时找不到原生 IO4 手台的问题。原版 `amdaemon.exe` 最多收集 32 条 HID 路径，之后才检查 SEGA 厂商和板型。如果 SimGEKI 的原生输入接口排在第 33 位或更后，Windows 可以正常识别设备，游戏却看不到它。

Mod 在原生进程的枚举阶段筛选设备，优先保留 SimGEKI 的 `VID_0CA3&PID_0021&MI_04&COL01`。其他 SEGA 候选仍交给游戏原有的板型、板号和能力检查。支持手台的原始 IO4 模式（固件模式 1）。如果使用 Segatools，应使用其原生 IO4 直连配置，即 `[io4]` 下 `enable=0`。

## 安装与还原

1. 从 [Releases](https://github.com/SimDevices-Project/mu3-native-io4-fix/releases) 下载发行 ZIP 并解压，保留脚本与 `mod` 子目录的相对位置。
2. 退出游戏和 `amdaemon`。在解压目录打开 PowerShell，把下面的路径换成客户机上**包含 `amdaemon.exe` 的目录**。

   ```powershell
   .\IO4Fix.ps1 -Action Status  -GameDirectory "D:\Games\SDDT\package"
   .\IO4Fix.ps1 -Action Install -GameDirectory "D:\Games\SDDT\package"
   ```

3. 看到 `Install complete` 后，按原来的方式启动游戏。要卸载，退出游戏后运行：

   ```powershell
   .\IO4Fix.ps1 -Action Restore -GameDirectory "D:\Games\SDDT\package"
   ```

首次安装会在游戏目录保存原件 `amdaemon.exe.io4fix-original`。请保留这份备份。还原前会校验备份，重复安装和还原均可安全执行。安装过程中遇到未知版本或第三方修改会停止，并显示当前文件的 SHA-256。

## 适用范围

按可执行文件指纹判断兼容性。在 SDDT 1.50 游戏目录核对的原版 `amdaemon.exe` 为 11,468,800 字节，SHA-256 如下：

```text
962c76331306d0839afd40808ea99d83e651d39c4708c448ade0c77e8bc0a1b0
```

安装 v0.1.0 后该文件的 SHA-256 为 `f4f7dc1e454d7cf1732549fc4faac9f8b0299af40977e305a213f921198605f7`。

`mu3-mods-3.8.1` 的 `.mm.dll` 由 Unity 加载并修改 `Assembly-CSharp`。原生 IO4 的发现发生在另一个程序 `amdaemon.exe` 里，所以本 Mod 对本地游戏文件应用可还原的补丁。安装不需要 BepInEx。仓库与发行包只提供 Mod 自身的代码和数据。

本 Mod 处理的是 HID 枚举顺序。Windows 需要已经枚举出手台的原生接口，游戏打开控制器后的心跳与握手仍由原固件负责。

## 开发与测试

发行包内已带组装好的 `mod/collect.bin`。安装和还原只需 Windows PowerShell 5.1 或更高版本。从源码重建这 576 字节的补丁可运行 `python tools/build_payload.py`，需要 GNU x86-64 binutils 的 `as` 和 `objcopy`。开发测试需要自备上面列出的原版可执行文件。下面两项测试都在临时副本上工作。

```powershell
.\tests\test_installer.ps1 -ReferenceGameDirectory "D:\Games\SDDT\package"
py -3 -m pip install unicorn==2.1.4 pefile==2024.8.26
py -3 tests\test_collector.py "D:\Games\SDDT\package\amdaemon.exe"
```

安装测试覆盖文件校验、重复安装、备份损坏和逐字节还原。枚举测试在 Unicorn 中执行原版及修补后的 x64 枚举函数，用模拟的 Windows HID 接口表控制手台排名，检查返回路径、排序和 32 槽的写入边界。实机验证时可让同一台客户机保持外设连接顺序，分别用安装前后的版本启动，比较游戏能否识别原生 IO4。
