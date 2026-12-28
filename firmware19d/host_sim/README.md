# D1-19D 主机回归

从源码包根目录运行。需 Python 3、C11 编译器、项目 Python 依赖与 Matrix16 字库。本项目 Windows 环境使用 MSVC。页面测试另需 Node、Playwright 和本地 Chromium。

```powershell
python -B -X utf8 -m unittest discover -s firmware19d/host_sim -t . -v
python -B -X utf8 -m unittest discover -s firmware19d/service -p "test_*.py" -v
python -B -X utf8 firmware19d/font/build.py --check
python -B -X utf8 -m firmware19d.host_sim.snake_demo --check
node firmware19d/host_sim/test_setup.cjs
node firmware19d/host_sim/test_web.cjs
python -B -X utf8 -m firmware19d.host_sim.phone_frames
```

上述命令使用模拟硬件和拦截的请求。手机测试采用测试数据。端到端验证仍需检查实物、站点连接和移动操作系统的弹窗。

## 无线诊断

`test_d1_network` 用模拟供电和时钟检查 STA 与热点切换、省电策略、每秒信号更新、TLS 调用计时、MQTT 应答时刻和改绑失败后的回退。模拟时长只用于核对计数与时序，不能代表实板速度。`test_d1_console` 检查 USB 显式状态查询中的主题、主机和故障字段，并确认通用 HTTP 状态和开机输出不带绑定详情。`test_d1_setup` 检查经过授权的手机设置页数据。

## 游戏中心

在仓库根目录运行 `python -B -X utf8 -m unittest firmware19d.host_sim.test_d1_game -v`，直接编译固件使用的 C 代码，检查球拍、砖墙、赛道、菜单、断线和各游戏的结算。配合 `test_d1_console` 检查侧键、云消息和停屏存储，配合 `test_d1_store` 检查四个独立纪录与旧版兼容性。模拟输入不会连接蓝牙或访问真实终端。

## 贪吃蛇单项演示

从 host_sim 双击 Snake-Demo.cmd，或将上述 snake_demo 命令末尾的 --check 去掉。方向键转向，A 开始或恢复，空格暂停，C 模拟手柄断开或回连。失去焦点会暂停。窗口使用主机编译的生产 C 引擎，退出时不会保存最高分。

test_d1_snake 检查规则、断线和原型帧。test_d1_pad 使用模拟 NimBLE 事件和输入报告，test_d1_console 模拟云消息、USB 与模式切换，test_d1_store 检查高分写入与损坏恢复。service/test_stadia_monitor.py 只使用假串口。

## 仅限台架的串口注入

先用 status 确认主机供电、正在正常播放、没有故障或待写操作、STA 运行且不在设置状态。每次启动满 10 秒后两项共用一次机会，只有 USB 串口可以执行。实板将暂时停止点亮和联网，测试前应确认没有业务下发或写入。

- `usb suspend-test` 在播放时否决主机许可 1 秒。
- `usb storage-test` 调用与设置保存相同的停屏流程，在放电开始约 60 ms 后否决主机许可 1 秒。测试不调用 NVS 保存。

期望 usb.pauses 增 1，ARM 和两个使能关闭，放电合格后重新检查原主机及电气条件。恢复后检查亮度、滚动设置、显示宽度、fps 和云订阅状态。任一保护故障应停止测试并记录，禁止自动解锁。两项均不让电脑休眠，无法替代真实主机睡眠唤醒或外部波形测量。
