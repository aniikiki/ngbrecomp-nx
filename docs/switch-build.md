# 从零构建 Switch 版

在 **nx** 分支的仓库根目录运行 `bash packaging/switch/build-player.sh`。这个入口构建主游戏、街机版和正式版设置菜单，校验通过后输出 `build/switch-player/dist/ngb-startup.nro`。脚本只在本机工作，不会上传、发布或访问 Switch。

## 新机器第一次构建

1. 安装 Git、Bash 和带 Linux 容器支持的 Docker，启动 Docker。建议给虚拟机分配至少 8 GiB 内存，并为镜像、驱动和临时文件预留 15 GiB 磁盘空间。使用 XISO 时再预留约 6 GiB 解包空间。已验证的主机为 Apple Silicon Mac 和 OrbStack。
2. 准备自己的美版零售光盘（NTSC-U）。可以使用完整解包目录，也可以使用 XISO。目录根层应有 `default.xbe`、`NinjaTrilogy.xbe` 和原版 AFS 文件。构建使用归档中的纹理位置生成索引，只提供 XBE 不够。
3. 在检出的仓库根目录执行以下命令。首次运行需要联网下载 NXVK、工具链、依赖和图标。无需在宿主机安装 Python、devkitPro、CMake 或 Vulkan SDK。

```bash
git switch nx
bash packaging/switch/build-player.sh "/path/to/game_files"
```

也可以直接传入镜像。

```bash
bash packaging/switch/build-player.sh "/path/to/ngb.xiso"
```

如果已经将游戏解包到 `game_files/` 或将镜像放在 `disc/ngb.xiso`，可省略参数。两者都存在时优先使用解包目录。也可用 `NGB_GAME_DIR` 指定目录，命令行路径优先。

```bash
bash packaging/switch/build-player.sh --check
bash packaging/switch/build-player.sh
```

`--check` 单独核对两个 XBE 的 SHA-256 和 206 个 AFS 文件的名称及长度。首次检查可能需要准备 Docker 镜像，传入 XISO 时也会解包。检查不编译游戏。正式构建还会校验纹理索引。

## 产物与验证

| 路径（相对 `build/switch-player/`） | 用途 |
| --- | --- |
| `dist/ngb-startup.nro` | 唯一需要安装的程序。游戏文件仍由玩家自行准备，参见 [安装说明](../README.md#首次安装)。 |
| `dist/SHA256SUMS` | 程序、符号和两份构建记录的校验和。 |
| `dist/native-build.json` | 版本号、源码与依赖指纹、着色器版本、原生替换和代码检查结果。 |
| `dist/linked-inputs.txt` | 此次构建提交给链接步骤的 47 个代码单元及其 SHA-256。 |
| `dist/symbols.gz` | 本地符号表，用于排查故障。 |
| `build.log` | 最近一次游戏编译的输出，不随 NRO 分发。 |

构建会检查寄存器入口、原生替换、计数器清除、故障处理、图标、版本信息和 RomFS 内容。校验失败时脚本返回非零状态，保留上一份已验证的 NRO。需要独立复核时，在 `dist/` 目录执行 `shasum -a 256 -c SHA256SUMS`，Linux 上也可以使用 `sha256sum -c SHA256SUMS`。

## 构建输入和隔离

- `packaging/switch/player/VERSION` 是正式版版本号。`Dockerfile.nxvk` 固定 devkitA64 基础镜像和 Rust 工具链，`build-nxvk.sh` 固定 NXVK 提交，`player/sources.lock` 固定渲染依赖和校验和。
- 每次在 `work.XXXXXXXX/` 新目录里生成两套 C 代码，编译所有游戏目标文件和原生实现。容器把这个新目录挂载为 `/work/build`，源码和解包后的光盘只读。无需 `build/switch-runtime/`、旧 NRO、旧目标文件、实验报告或预生成的 `src/recomp/gen*`。`build-runtime.sh` 仍用于开发测试。
- `player/inputs/` 包含十份压缩的 GCC 执行计数，以及渲染器的管线配方和 SPIR-V 预热数据。`manifest.json` 记录解压后的哈希和渲染器兼容版本。它们是正式构建输入，不能用任意实机缓存代替。
- 启动画面的主标题在构建时使用仓库内的 `assets/fonts/LiberationSerif-Bold.ttf` 绘制。`branding/loading-caption.gz` 只保存原有的 `Loading` 字形。构建无需宿主机字体，游戏运行时也无需加载字体文件。
- GCC 15 把编译路径和源码位置纳入部分训练数据标识。构建会在空目录中创建相应子路径，并为第 29 号单元保留训练时的矩阵写法。更换编译器、训练样本或图形代码后如匹配失败，应核对相应源码和数据，保留严格校验。
- NXVK 在 Horizon 上把编译日期和时间纳入驱动缓存标识。构建固定补丁版本的驱动时使用 1.01 的时间值。升级驱动或修改补丁时应重新核对缓存兼容性。

## 空间和故障处理

正常退出时自动清理本次临时目录。`downloads/` 缓存校验过的依赖包，`nxvk/` 保存固定版本的驱动源码和编译结果。没有构建运行时可以删除这两个缓存，下次按需重建。要完整重来，先另存需要的 `dist/`，再删除 `build/switch-player/`。无需清理其他开发目录。

- 内存不足时可执行 `NGB_BUILD_JOBS=2 bash packaging/switch/build-player.sh`，默认游戏编译并行数为 3。
- 排查编译失败时加 `--keep-work` 保留本次工作目录。里面有光盘衍生数据，不要提交或分发。确认没有构建仍在运行后，才可处理异常断电留下的 `.building/` 空锁目录。
- 需要复用单独管理的依赖时，`SWITCH_IMAGE` 指定兼容的本地 Docker 镜像，`NXVK_DIR` 指定已经应用仓库补丁并编译好的 NXVK 检出目录。提供的驱动按只读方式使用。默认流程无需这两个变量。
