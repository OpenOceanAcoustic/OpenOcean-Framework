# OpenOcean 0.0.1-alpha.1 内部评估包

本目录是 Windows x86_64 便携发行版。解压后运行：

```powershell
powershell -ExecutionPolicy Bypass -File .\verify_openocean.ps1
powershell -ExecutionPolicy Bypass -File .\start_openocean.ps1 -OpenBrowser
```

默认服务只监听 `127.0.0.1:8765`，运行数据写入首次启动创建的
`workspace/`。可用 `-Workspace <path>` 和 `-Port <port>` 覆盖。

启动器会通过官方 Installer 的 `ensure` 命令注册 bundled OOB Compute
与 OOB SHD Writer；相同 digest 是 no-op，同版本不同 digest 会拒绝启动。

这是 `v0.0.1-alpha.1` 内部评估包，不代表 PBE-09 Production Closed。
公开发布前必须拍定 Framework 的正式许可证。
