# 鼠量 MouseMeter

一个停在 Windows 任务栏系统状态区左侧的极简鼠标电量图标。原生 Win32/GDI+，单文件、无服务、无网络、无面板。

**当前已安装版本：V24 beta（1.1.0-beta.1），仅 77,824 字节。**

> **正在征集真实鼠标测试结果：** [你的鼠标能显示电量吗？（以 Issue #2 为准）](https://github.com/Xuhaorannnn/mouse-meter/issues/2)。目前仅 ATK 真机验证；其他品牌请先看兼容性边界，不夸大支持范围。

![状态展示](showcase.png)

## 外观与操作

- 1×2 整体：100% DPI 下为 **32×16 px** 任务栏子窗口，电池图案约 24×13 px；固定在托盘展开箭头左侧，保持 2 px 画布间距。
- iPhone 风格动态电量图标：
  - 电量充足：实心电池 + 反差数字（浅色任务栏黑底白字，深色任务栏白底黑字）。
  - 充电：苹果绿电池 + 白色数字与闪电。充电百分比按电压平滑估算，tooltip 明确标注“约 xx%（充电估算）”。
  - ≤20%：左侧 1/5 苹果红、其余半透明、白字。
  - 休眠/未读取：中性灰与 `--`，不编造实时值。
- 左键无动作（已移除拖动与位置保存）；右键菜单仅有「开机自启」和「退出」。
- 鼠标悬停立即显示原生 tooltip：电量、充电/电池供电、电压；没有延迟的托盘 Tooltip。
- 休眠轮询约 **5 秒**；悬停会立刻主动查询；正常连接约 3 秒；充电约 1 秒。
- 内嵌为 `Shell_TrayWnd` 子窗口，不注册原生托盘通知项，不影响其他托盘图标；Explorer 重启后自动重建。

## 鼠标协议支持（诚实边界）

| 设备/路径 | 状态 |
|---|---|
| ATK 8K 无线接收器 373B:101B | 已真机验证 |
| ATK X1 Ultimate 有线充电 373B:103D（Compx FF02:0002） | 已真机验证；充电为 1，百分比 95%，电压 4097 mV |
| 373B 系列 PID 111A / 11D9 / 11FE | 同一协议的白名单推测，未逐型号实测 |
| 其他鼠标：Windows PnP 电量属性 `DEVPKEY_Bluetooth_Battery`（实验） | 已实现只读回退并编译；本机没有可提供该属性的非 ATK 鼠标，**尚无真机阳性验证**；读取失败时与以前一样提示未检测到鼠标电量，不影响 ATK |

> 这不是“全品牌通用版”。通用 PnP 回退仅在找不到 ATK HID 时启用：只接受 class=Mouse 或名称含 mouse/鼠标/鼠標 的设备，读取 Windows 暴露的 0–100 电量，不支持充电位和电压，tooltip 标为“系统电量 · 设备名”。兼容性以实测为准，欢迎提供真实设备反馈。

## 已安装（当前用户）

```text
C:\Users\33509\AppData\Local\Programs\MouseMeter\MouseMeter.exe
```

- 开机自启：`HKCU\Software\Microsoft\Windows\CurrentVersion\Run\MouseMeter`
- 快捷方式：`%APPDATA%\Microsoft\Windows\Start Menu\Programs\MouseMeter.lnk`
- 版本：V24 beta；77,824 字节（76 KiB）
- SHA-256：`0A11E9483D2646FB1D9A9AC938CC82545928A6CA53384DF90A8DBE6126386259`
- 来源：`..\dist\MouseMeter.exe`；构建后经 `install.ps1` 复制并开启当前用户自启。

## 实测

- 真机充电实拍（V24 beta 安装版）：`work/v24-final-installed.png`，绿色电池显示 94%/闪电。V22/V23 曾记录 95%、89–90% 充电估算是真机。历史 `work/v22-charging-installed.png` 等保留。
- 父子关系：`GetParent(badge) == Shell_TrayWnd`，WS_CHILD；托盘打开/关闭采样无闪烁。`NotifyIconSettings` 中无 MouseMeter 条目。
- 进程资源：约 17 MB 工作集、2.9 MB 私有内存（开机后短时；随系统缓存浮动）。
- 相关计划：可公开分发的产品化/发布包在 `..\mouse-meta`，其中包含诚实披露实验状态的投稿文案、官网草稿和盈利方案；因缺少用户账号/收款身份，尚未实际对外投稿或产生收入。

## 源码结构（V24 beta）

- `src/main.cpp` ~1,180 行：只保留一个当前渲染器 `RenderIOSBattery`、任务栏子窗嵌入、ATK HID、实验 PnP 回退、tooltip、右键自启/退出、预览/高分辨率导出。
- `build.ps1`：Zig 原生编译（x64 Windows GNU，`-Os -static -s`），无运行库依赖。
- `tools/MouseMeterDiag.exe`：只读兼容性诊断工具（23 KiB，无网络、不改文件）。**直接运行即可，不接受参数**：`tools\MouseMeterDiag.exe > report.txt`。它可列出当前鼠标设备、Windows 暴露的 PnP 电量属性、ATK 私有 HID 接口与 usage；便于用户反馈其他型号，不读取个人文件。
- `install.ps1` / `uninstall.ps1`：当前用户安装/卸载。
- `art/*-1024.png`：1024 px 透明渲染；`showcase.png`、`preview/states.png`：状态展示图（设计稿）。
- `..\work\main_v23_before_pnp.cpp`：V23 稳定版源备份（不含实验 PnP 回退）；`work/pnp_probe.cpp`：原生 SetupAPI 属性探测程序。

## 构建

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Preview
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File .\install.ps1
```

预览构建接受 `--preview=normal|charging|low|full|single|mid|sleep|empty`、`--darkbar`、`--size=1024 --export=路径.png`，只用于测试与导出；发布版只读真实鼠标数据。

## 参与、反馈与透明度

- [参与开发与测试](CONTRIBUTING.md) · [设备兼容性矩阵与诚实边界](docs/COMPATIBILITY.md) · [更新记录](CHANGELOG.md)
- 遇到不显示或想报告新鼠标：请使用 [问题模板](.github/ISSUE_TEMPLATE/bug_report.yml) 或 [设备反馈模板](.github/ISSUE_TEMPLATE/device_report.yml)，附上 `MouseMeterDiag.exe` 的输出并先移除不想公开的信息。
- GitHub Actions [构建工作流](.github/workflows/build.yml) 会在 Windows 上从源码重新编译主程序和诊断工具，并上传构建产物。没有签名证书时，下载 exe 可能触发 SmartScreen；可从源码自行构建核对。
- 本项目采用 [MIT 许可证](LICENSE)。无遥测、无广告、无网络请求；默认不建议第三方“付费加速/去广告/代装”服务。
- 投稿、反馈与合作邮箱：`xuhaoran369@gmail.com`、`3350979559@qq.com`。
