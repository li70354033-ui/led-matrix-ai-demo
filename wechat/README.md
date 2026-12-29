# 点阵信箱 · 信箱服务 v0.9.2

微信体验版保留 0.9.1。信箱服务同时支持旧固件的 15 分钟周期和新固件的 60 分钟周期。先更新云函数，再接入新版设备。手机端登录有效期不变。

请先读 [五台样品使用与开发手册](../docs/D1-20D.md)。已接入信箱的设备只允许微信远程发文字。云函数仅向已登记的独立主题发送唤醒信号，通知是否被接受与设备回执分开显示。

首次构建见[准备开发环境](../docs/D1-20D.md#build)，增加新板见[维护端部署](../docs/D1-20D.md#deploy)。小程序的唯一入口为 `pages/mailbox/index`。未加入设备时只能输入屏上六位码。每位成员单独取码，无设备目录、扫码认领或独占所有者。登录复用 `d1-check`，设备与成员操作使用独立的 `d1-mailbox`。

## 本机开发

在 Windows PowerShell 7 下从本目录执行。需要 Node.js 和微信开发者工具自带的 wcc、wcsc。输出目录与源码分开，打包时使用新目录。

```powershell
.\check.ps1 -Out 'D:\D1-output\mailbox-check'
.\mailbox\build.ps1 -Template -Out 'D:\D1-output\mailbox-template'
.\tests\mailbox-build.ps1 -Out 'D:\D1-output\mailbox-fake-fleet'
```

第一条运行离线测试、检查页面依赖并编译渲染。第二条准备无设备凭证、无登录配置的模板，第三条只用虚拟设备检查打包与身份匹配。微信开发者工具应导入构建产物中的 `client`。字库由脚本从固件生成。请勿直接导入源码根目录或把云函数文件放进小程序。

## 旧版记录

- [D1-20B-1](../docs/D1-20B-1.md) 记录双微信身份和标记隔离测试。登录函数代码仍在 `uniCloud-alipay/cloudfunctions/d1-check`。
- [D1-20B-2](../docs/D1-20B-2.md) 是早期的两台模拟设备实验。
- [D1-20B-3](../docs/D1-20B-3.md) 记录手机接入模拟屏后改用共享权限的经过。模拟入口仅保留在源码，需显式指定 `-Simulation`。本版不上传 `live` 或 `simulation`。

## 登录与配置参考

[登录流程](https://developers.weixin.qq.com/miniprogram/dev/framework/open-ability/login.html) · [微信服务端校验](https://developers.weixin.qq.com/miniprogram/dev/server/API/user-login/api_code2session.html) · [微信网络规则](https://developers.weixin.qq.com/miniprogram/dev/framework/ability/network.html) · [uniCloud URL 化](https://doc.dcloud.net.cn/uniCloud/http.html) · [环境变量](https://doc.dcloud.net.cn/uniCloud/cf-env-variables.html) · [费用](https://doc.dcloud.net.cn/uniCloud/price)
