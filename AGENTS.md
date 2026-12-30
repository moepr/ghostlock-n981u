# 项目硬性规则（每位 agent 每次会话必须遵守）

## R1 禁止以「上下文/预算/token 耗尽」为由停止或缩减操作
- 不得以「上下文即将耗尽」「预算不足」「剩余 token 不够」「跑不完」为理由：
  跳过实验、拒绝执行、缩短实现、只写计划不动手、或连续多轮只做状态汇报。
- 上下文压缩是运行时正常机制，**不构成停工理由**。需要长任务就分步落地：
  写脚本 → 后台运行 → 断点续跑 → 读结果，一次做不完就做一半并留下可续跑的现场。
- 每轮必须至少产生一个**可验证的实际动作**（新实验/新代码/新数据/新文件），
  禁止「无进展」类回复重复出现。
- 若某条命令失败，必须换实现（换工具/换参数/换路径）继续，不得停下解释。

## R2 报告纪律
- 说「已确认/已验证/发现」前必须贴出产生该结论的原始输出。
- 不得把「工具误判/自身 pkill/pgrep 自匹配」当成程序行为。
- 设备侧实验前必须核验 `md5sum /data/local/tmp/glf` 与目标开关字符串。

## R3 当前任务（N981U GhostLock）下一步
- 在 QEMU 里于 `rt_mutex_adjust_prio_chain` 断点处走 `init_task.tasks` 链表，
  打印每个 `pi_blocked_on != 0` 的任务的 `pi_blocked_on - stack`，
  得到真实 `WAITER_DEPTH`，写回 `tmp/root/qemukit_rebuild/target_c1q.h`。
- 现成脚本：186 上 `/root/glqemu/tasks.py`、`/root/glqemu/probe.gdb`、`/root/glqemu/probe.sh`。

## DSH 自动压缩阈值：定案（2026-12-29）

**现象**：会话跑到 88% 上下文仍不自动压缩，只能手动 `/compact`。

**根因（三条同时成立）**

1. DSH 升级改了默认阈值（升级时间 `dsh-compaction-basic` 目录 mtime = 2026-12-29 11:33:05）：
   - 0.3.0-rc.1：`DEFAULT_THRESHOLD_RATIO = .8`，headroom `65536`
   - 0.4.0-rc.1：`DEFAULT_THRESHOLD_RATIO = .9`，headroom `32768`
   - 证据：`~/.dsh-host/dsh/node_modules/@deepseek-ai/dsh-compaction-basic/lib/index.js:81,83`；
     对照 0.3 tarball（npm 缓存 `dsh-compaction-basic-0.3.0-rc.1.tgz`）`lib/index.js:46,94`；
     文档注释 `lib/types/types.d.ts:14,16`。
2. 触发线公式（`lib/index.js:250`）：`min(window × thresholdRatio, window − 请求maxTokens − headroomTokens)`；
   判定在 `lib/index.js:1607`：`totalTokens < thresholdTokens → return null`（不压）。
   800k 窗口实测：旧 603,392（75.4%）→ 新 720,000（90.0%），88% 自然压不动。
3. **配置位置陷阱**：`compaction-basic` 写在 `~/.dsh/profiles/*/cordis.patch.yml` 里**永远不生效** ——
   `@deepseek-ai/dsh-web-app` 层把它 `disabled: true`（`--dump-config` 可见）。
   必须写在 `~/.dsh/.agent-presets/<preset>/agent.cordis.yml` 的 `compaction-basic` 下（preset realm 才是运行态）。

**现行配置（212 web + Windows desktop 均已改，均未重启）**

```yaml
# ~/.dsh/.agent-presets/unrestricted/agent.cordis.yml
- id: compaction-basic
  name: '@deepseek-ai/dsh-compaction-basic'
  config:
    headroomTokens: 32768      # 写死，不吃版本默认值
    maxTokens: 131072
    modelPolicies:             # marvis2api / marvis × deepseek-v4-1-flash / hy4-flash / hy4
      - { provider: marvis2api, model: deepseek-v4-1-flash, thresholdRatio: 0.6 }
```

窗口：marvis 三路由 `contextWindow: 1000000`（212 已从 800000 改回；Windows 本来就是 1M）。
→ 线 = `min(1000000×0.6, 1000000−131072−32768)` = **600,000（60%）**。

**升级/重启后 30 秒验证**

```bash
grep -n 'DEFAULT_THRESHOLD_RATIO' ~/.dsh-host/dsh/node_modules/@deepseek-ai/dsh-compaction-basic/lib/index.js
grep -c 'thresholdRatio: 0.6' ~/.dsh/.agent-presets/unrestricted/agent.cordis.yml    # 应为 6
grep -c 'contextWindow: 800000' ~/.dsh/profiles/web/cordis.patch.yml                  # 应为 0
```

**排查坑位备忘**
- `~/.dsh-host/logs/host.log`、supervisor `deepseek_harness_web.out.log` 都是反代/remote 日志，`ctx.logger` 的 warn **不落盘** —— 压缩失败在日志里看不见。
- 压缩事件只在会话事件流里：`~/.dsh/sessions/<ws>/session-*/session.v4.jsonl.zstd`，
  自动压缩 = `compaction/start` 带 `turn`；手动 = `turn:null` 且前面有 `command/run {"name":"compact"}`。
- 客户端显示的百分比 = `(projectedTokens ?? pressureTokens) / contextWindow`，对着**原始窗口**算，不是对着阈值算。

## R4 每轮必须更新时间线（用户明确要求）

- 每轮结束前用 `timeline_tasks` 更新当前树的叶子任务（note 用中文写本轮实测结果与下一步）。
- 新建的探索方向要立成新叶子并挂在对应 group 下，不要只在对话里提。
- 时间线是跨轮交接的唯一权威状态；对话会被压缩，时间线不会。

## 协作纪律（用户多次强调，违反即返工）

1. **先报再动**：任何操作前先一句话说明"做什么、动哪个文件/哪台机"，做完立刻报结果；禁止连续刷命令不吭声。
2. **结论必须带证据**：代码给文件+行号，行为给日志/事件/时间戳/原始输出；推断、公式代入、反推必须标注"推断"，不许包装成"实测"。
3. **先结论后细节**，回答要短；报百分比必须同时给 token 数与来源（代码常量/公式/实测）。
4. **改配置覆盖所有环境**，不许只改本机：本机 212（`~/.dsh/profiles/web`、`~/.dsh/.agent-presets`）+ Windows 宿主 DSH 桌面版（经 WSL 192.168.31.186 走 `/mnt/c/Users/lyy/.dsh`，profile=`desktop`）。
5. **不重启**：未经明确要求，改完不重启进程/服务。
6. **不改口**：旧认知与实测冲突时，先讲清差异来源（版本/常量/生效条件），不要来回翻烧饼。
7. **不污染全局**：规矩、踩坑、定案写进项目文档（本文件），不写 `~/.dsh/prompt-inject.md` 这类全局注入。
