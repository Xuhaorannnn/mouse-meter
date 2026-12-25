# 鼠量 MouseMeter

停在 Windows 任务栏系统状态区左侧的一枚极简鼠标电量电池。原生 Win32 / GDI+，单文件、不联网、不驻留服务。

**当前版本：v1.1.0-beta.3（V31）** · Windows 10/11 x64 · 82,944 字节（81.0 KiB）

> **正在征集真实鼠标测试：** [你的鼠标能显示电量吗？（Issue #2）](https://github.com/Xuhaorannnn/mouse-meter/issues/2)。目前 ATK 两条路径已真机验证；其他品牌请先看兼容性边界，不夸大支持范围。

![鼠量 MouseMeter 展示](showcase.png)

## 这次更新了什么（V25 → V30）

- **修复全屏游戏按 Win / Win+Tab 时左闪（V30–V31）**：记住普通桌面的托盘锚点；当前景是无边框全屏游戏、Win 打开的 Start 面板或 Task View 时，Windows 会临时加宽托盘。此时继续使用普通桌面的锚点，并把新锚点延后确认，不再跟着临时宽度向左跳动。
- **平滑自绘信息卡**：弃用会闪烁、有系统延迟的原生 Tooltip。悬停立即出现深色玻璃小卡，淡入并轻轻上浮；移开平滑淡出；数据刷新原位重绘，不重排、不跳动。
- **紧凑自适应宽度**：不再固定宽度留一大片空白。电量读数约 150 px，长状态 205–235 px，最多 246 px；高度、字号与间距统一，最长单行自动省略，超长系统设备名不会撑破卡片。
- **更快响应**：休眠轮询约 5 秒；鼠标进入图标立即显示并主动查询；正常连接约 3 秒；充电约 1 秒。
- V25–V30 的功能与源码见本仓库；之前的更改记录在 [CHANGELOG](CHANGELOG.md)。

## 外观与操作

- **1×2 固定位置**：100% DPI 下为 32×16 px 任务栏子窗口；电池主体约 24×13 px，固定在托盘展开箭头左侧 2 px。不注册原生通知图标，不占用、不挤走其他托盘图标。
- **iPhone 风格电池**：
  - 电量充足：实心电池 + 反差数字（浅色任务栏深墨底白字，深色任务栏白底黑字）。
  - 充电：苹果绿 + 白色数字与闪电；按电压平滑估算时，卡片明确标注“约 xx%（充电估算）”。
  - ≤20%：左侧 1/5 苹果红，其余半透明、白字。
  - 休眠/未读取：中性灰或 `--`，不编造实时值。
- 左键无动作；右键菜单仅有「开机自启」与「退出」。
- 嵌入 `Shell_TrayWnd` 子窗口，托盘开合不闪烁，Explorer 重启自动重建。
- 只读、无网络、无遥测、无广告。

## 鼠标协议支持（诚实边界）

| 设备 / 路径 | 状态 |
|---|---|
| ATK 8K 无线接收器 `373B:101B` | **已真机验证**；多次真实读数 |
| ATK X1 Ultimate 有线充电 `373B:103D`（Compx FF02:0002） | **已真机验证**；充电绿色、真实百分比与电压 |
| ATK `373B:111A / 11D9 / 11FE` | 同协议白名单推测，**未逐型号实测** |
| 其他鼠标：Windows PnP 电量属性 `DEVPKEY_Bluetooth_Battery`（实验） | 已实现并编译只读回退；本机没有可阳性验证的非 ATK 设备，**尚无真机阳性报告** |

> 这不是“全品牌通用版”。PnP 回退仅在找不到已支持的 ATK HID 时读取系统暴露的 0–100 电量，不支持充电位/电压，并显示“系统电量 · 设备名”。读取失败时仍提示未检测到鼠标电量，不影响 ATK 路径。

## 下载与安装（当前用户）

从 [Releases](https://github.com/Xuhaorannnn/mouse-meter/releases) 下载最新 beta 的 `win-x64.zip`，解压后运行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\install.ps1
```

安装位置：`%LOCALAPPDATA%\Programs\MouseMeter\MouseMeter.exe`；开启当前用户开机自启并建立开始菜单快捷方式，无需管理员权限。卸载运行 `uninstall.ps1`。未签名 exe 可能触发 SmartScreen，可从源码自行构建核对。

## 构建

环境：Windows x64、PowerShell、Zig 0.15.2；运行时不依赖 .NET 或 Python。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Preview
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File .\install.ps1
```

预览构建：`--preview=normal|charging|low|full|single|mid|sleep|empty`、`--darkbar`、`--size=1024 --export=路径.png`。仅用于视觉回归与导出，正式发布构建不含 `PREVIEW_STATES`。

## 实测与检查

- 真实充电读数：绿色电池 + 百分比 + 闪电；真实无线读数：电池芯片 50–95% 区间多次实测（V22–V30）。
- 进程资源（本机 2560×1440，100% DPI）：约 17–18 MB 工作集、2.9 MB 私有内存（随系统版本与缓存浮动）。
- 父子关系：任务栏 `Shell_TrayWnd` → MouseMeter 的 32×16 子窗；`NotifyIconSettings` 中无 MouseMeter 条目。
- 安装包内 `MouseMeter.exe` 的 SHA-256：`8FAA0EBEE8CE68290229E0CE86E722700641982294B848BA36DE38114ED268E4`（以对应 Release 的 `SHA256SUMS` 为准）。
- 全屏回归：用 2560×1440 无边框全屏窗口连续模拟 Win 与 Win+Tab 开关，并覆盖前景窗口瞬间为零的 Task View 过渡；徽章屏幕位置始终为 `(2159, 1408)–(2191, 1424)`，零漂移。

## 源码结构

- `src/main.cpp`：单文件实现，ATK HID 协议、PnP 只读回退、状态轮询、iOS 电池绘制、任务栏子窗、自绘信息卡动画、右键自启/退出、预览与导出。
- `build.ps1`：Zig 原生编译（x64 Windows GNU，`-Os -static -s`）。
- `install.ps1` / `uninstall.ps1`：当前用户安装/卸载，无安装器常驻。
- `tools/MouseMeterDiag.exe`：只读兼容性诊断工具（无网络、不改文件）。直接运行并重定向即可：`tools\MouseMeterDiag.exe > report.txt`。
- `showcase.png`、`preview/states.png`、`art/*-1024.png`：展示与设计素材。

## 参与、反馈与透明度

- [参与开发与测试](CONTRIBUTING.md) · [兼容性矩阵](docs/COMPATIBILITY.md) · [更新记录](CHANGELOG.md)
- 不显示或想报告新设备：请用 [问题模板](.github/ISSUE_TEMPLATE/bug_report.yml) 或 [设备反馈模板](.github/ISSUE_TEMPLATE/device_report.yml)，附上 `MouseMeterDiag.exe` 输出并先移除不想公开的个人信息。
- GitHub Actions [构建工作流](.github/workflows/build.yml) 在 Windows 上从源码重新编译主程序与诊断工具并上传产物。
- MIT 许可证 · 无遥测、无广告、无网络请求。
- 反馈邮箱：`xuhaoran369@gmail.com`、`3350979559@qq.com`。
