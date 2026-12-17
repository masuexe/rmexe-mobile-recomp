<!-- reviewed-through: ad06ac4 (2026-11-18) -->
# LESSONS.md — 工程教训与回归防线

> **3-Day 晋升规则**：同一类教训在 **3 个不同日期** 重复出现时，必须晋升为 `AGENTS.md` 中的硬性规范，或在 `tools/gate.py` 中落地为自动化门禁检查。

## 已沉淀教训

### [2026-12-17 | v0.2.2] SDL 像素回读测试要按实际渲染尺寸创建隐藏窗口
- 在 sdl2-compat 2.32.74 与 SDL 3.4.22 下，初始 240×260 的 dummy 窗口经运行时调整尺寸后，读取 (361, 361) 仍会报视口越界。原生 SDL2 未复现。
- 创建窗口时直接使用 720×780，保留高清文字、背景和透明像素断言。用同一兼容层对比确认旧测试失败、新测试通过。

### [2026-12-15 | #8] 游戏退出不能销毁启动器借出的 SDL
- **根因**：返回启动器先走保留窗口的清理，随后析构仍调用全局 `SDL_Quit()`；启动器继续使用旧的窗口和渲染器。
- **对策**：统一幂等清理，按所有权释放 SDL；用无游戏资产的 SDL 测试走菜单，验证连续返回两次仍能绘制，并检查独立运行仍能正常退出。
- **回归测试**：误选「退出游戏」会以 0 提前退出，CTest 必须同时检查全部断言结束后的成功标记。

### [2026-12-15 | #8] 战斗渲染要分别测逻辑帧和显示帧
- **观察**：两作战斗都会整屏重绘背景。静止时连续多次提交的高清纹理常常完全一样，触控按键和提示仍可能变化。
- **对策**：仅在画面完整覆盖且不透明时批量复制，文字层为空的行直接放大。重复子帧比较合成后的像素再决定是否上传，仍然绘制触控层并提交显示。测量从进入战斗开始，分别记录逻辑帧间隔和显示提交次数。

### [2026-12-13 | Android] 固定发布签名并隔离打包资源
- **根因**：不同环境的调试证书导致覆盖安装报 `INSTALL_FAILED_UPDATE_INCOMPATIBLE`。旧版 `Copy` 任务还会在 `src/main/assets` 留下个人构建的 ROM，关闭打包选项后仍可能被带入 APK。
- **对策**：发布时用固定 JKS 签名并校验证书指纹。将资源同步到独立的构建目录，签名前检查 APK 内容。更换签名前需提醒旧版用户先备份存档。

### [2026-12-12 | #7] 单机启动也会构造完整的 PvP 状态
- **根因**：`generated_static_init` 用 `PvpEngineState{}` 重置全局状态。LoN 内嵌的 128 个回滚槽让临时对象超过 2 MiB，在 Windows x64 默认的 1 MiB 栈上触发 `0xC00000FD`。PoN 的回滚槽较小，同一启动路径可以通过。
- **对策**：在堆上一次分配全部回滚槽，保留固定窗口。Windows 发布构建对可用的双作双区资源执行单机启动测试。Linux 可在子 shell 中用 `(ulimit -s 1024 && ./build/rmexe_collection --game lon --lang en --headless --offline --fast-forward --max-frames 10)` 复测。

### [2026-11-18 | `ad06ac4`] PvP 钩子不得在 `LOBBY_WAIT` / `HANDSHAKE` 阶段拦截单机，退出须全量复位
- **根因**：`is_active()` 仅判断 `phase != Phase::IDLE`，导致处于 `LOBBY_WAIT` 或尚未建场的 `HANDSHAKE` 阶段时，`pvp_lon_intercept_ene_draw` 拦截了单机 `Ene.Draw`；且 `reset_common_exit_fields` 未清零 `eng.core`，`cleanup_and_restore_singleplayer` 未复位 `g_pvp_in_ene_hit_passthrough`。
- **对策**：战场拦截统一以 `is_arena_ready()` 为门控；退出清理必须复位 `eng.core = CoreT{}` 与全部全局 passthrough 标志，并在 PoN/LoN 自测中保留单机大厅回归用例（已纳入 `tools/gate.py` 契约检查）。

### [2026-11-17 ~ 2026-11-18 | `322a0ba`, `5bc6689`, `adad312`, `95b8ce4`, `dc98868`] GGPO 回滚与时间冻结链须保证快照完备与每帧清理
- **根因**：时间冻结（Dim-Chip / Counter Chain）与回滚重演期间，部分瞬态字段（如 `BtPanel.yokoku`、`tmp_muteki_cnt`、Buster 枪口/姿势视觉状态、Custom 槽、召唤隐藏状态）未纳入快照或未在规范逻辑帧边界清理，导致视觉错位或状态残留。
- **对策**：任何在战斗 tick 中读写的瞬态字段必须明确归属快照结构体或在规范 tick 边界显式清理/晋升，并由 `--pvp-self-test` 300 帧混沌回滚测试覆盖。

### [2026-11-15 | `4a13773`] 协议、鉴权与双区（JP/EN）差异须端到端联测
- **根因**：EN 版特有逻辑（如 Buster MAX 防护）及伪造 UDP 包边界条件，仅靠单端或单区自测无法暴露。
- **对策**：改动 `common/pvp_protocol.hpp`、`server/rmexe_server.cpp` 或 `runtime/pvp_*_engine.inl` 后，必须运行 `test_pvp_pon.py` 与 `test_pvp_lon.py` 覆盖 JP/EN 跨区对战与畸形包 fuzz 用例。
