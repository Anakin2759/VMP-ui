# 公共渲染后端接口方案

> 状态：PLANNED  
> 最后复核：2026-11-13  
> 责任范围：公共后端接口、外部实现注入、绘制资源和生命周期  
> 验收：公共头自包含、外部后端安装消费者测试、内置后端回归及失败重试测试

## 1. 目标

直接公开 `ui::render::IBackendRenderer`，宿主通过继承实现渲染后端，VMP-ui 调用该接口完成绘制。内置 GPU、SDL fallback 与外部后端最终使用同一个接口契约。无需额外设计 `ICustomRenderer` 或帧事件回调层。

库负责布局、控件绘制数据生成、顺序、裁剪和调度；后端负责设备资源、上传、绘制和提交。公共接口不暴露 Registry、EnTT、Eigen、SDL 对象。

## 2. 现状与必要改造

- `src/interface/IBackendRenderer.hpp` 已有初始化、清理、帧开始、批次、位图、帧结束和能力查询，但参数依赖 SDL，不能原样作为公共头。
- GPU 路径目前直接调用 `CommandBuffer::execute()`；该路径没有实现现有后端接口。
- `RenderFrame.cpp` 既有几何批次，又有文本/图片在收集期间直接调用 `drawCachedBitmap()` 的路径，不能假设全部输出都在 `BatchManager` 内。
- `TextRenderer`、`ImageRenderer` 根据 FALLBACK 类型选择 CPU 数据；需要改为明确的资源提供策略。`IconRenderer` 仍依赖 GPU 图集，必须迁移或显式声明阶段性不支持。
- 窗口创建时会立即触发图形上下文设置，不能等窗口创建完成后再安装后端，否则 GPU 可能已经认领窗口。

因此这是一项后端边界重构，不能承诺只换一个指针或所有控件渲染器完全不动。

## 3. 公共 API 方向

新增 `include/ui/render/IBackendRenderer.hpp` 与 `RenderTypes.hpp`。内部旧接口迁移到公共接口；过渡适配器仅用于迁移，避免长期维护两套近似接口。

接口草案（类型细节在实现前冻结）：

| 方法 | 契约 |
|---|---|
| `Initialize(const BackendInitInfo&) -> Result<void>` | 绑定一个窗口/绘制目标，明确 API 版本、目标尺寸与平台句柄 |
| `GetCapabilities() const` | 声明 SDF、位图、裁剪、混色等能力，避免用后端类型猜测能力 |
| `CreateTexture(const TextureDesc&, PixelView) -> Result<TextureHandle>` | 上传 CPU 资源，返回本后端生成的句柄 |
| `DestroyTexture(TextureHandle) noexcept` | 逻辑释放；后端负责等待在途 GPU 使用或延迟销毁 |
| `BeginFrame(const FrameInfo&) -> Result<void>` | 给出逻辑/物理尺寸、比例、清屏色和目标信息 |
| `DrawBatch(const DrawBatchView&) -> Result<void>` | 消费有序几何、索引、纹理、裁剪及明确的着色参数 |
| `EndFrame() -> Result<void>` | 成功提交本帧；不要求 CPU 等待 GPU 完成 |
| `AbortFrame() noexcept` | Begin 成功后中途失败时取消未提交帧、释放临时资源 |
| `Shutdown() noexcept` | 幂等清理，在原生窗口销毁之前完成 |

位图可以作为创建纹理后绘制纹理矩形的便捷路径。首版若保留 `DrawCachedBitmap`，必须同样满足顺序、缓存键和失败协议。

### 注入方式

推荐在 `CreateApplication` 的新增 options 重载中提供后端工厂，配置在窗口创建前生效。工厂为每个窗口产生 `unique_ptr<IBackendRenderer>`，实例由对应 Runtime 的窗口状态拥有。原有创建重载保持内置自动后端行为。

第一版固定窗口后端，不支持运行中热切换。未来按窗口选择也必须在窗口创建参数中指定，不能在 SDL GPU 已认领后直接替换指针。显式外部后端初始化失败应返回错误，不自动抢占为另一设备后端。

## 4. 类型和资源契约

- 公共头仅使用标准库及项目公共类型。原生目标采用平台判别类型：Win32 窗口指针、X11 整数窗口 ID 与 display 指针、Wayland surface/display 等分别表达；不把 X11 ID 当作指针。
- 目标句柄仅借用，生命周期到 `Shutdown` 返回为止。先提供 Windows 实现，其余平台未实现时明确返回不支持。
- `DrawBatchView` 使用只读 span。禁止直接把不同结构类型的 vector reinterpret 为公共顶点；优先让内部和公共层共用唯一顶点类型，或逐字段转换。
- 公共批次类型应与现有 `ui::render::RenderBatch` 改名/迁移协调，避免同命名空间重定义。
- 纹理句柄由后端返回，包含有效性/代际约定，禁止传递 `SDL_GPUTexture*`，禁止以字符串哈希直接代替唯一资源身份。
- 文本成形、测量和 CPU 光栅化先保留在库内。图片解码、字体和图标产出 CPU 像素，由选定后端上传；删除无必要的内部 GPU 上传依赖。
- 顶点、目标矩形使用逻辑坐标，左上原点。FrameInfo 给出 framebuffer 尺寸与实际缩放，裁剪转换和取整仅做一次。
- 明确 RGBA8/R8、row pitch、颜色空间、直通或预乘 alpha、采样模式与混合公式。当前顶点颜色与 opacity 分开传递，不能未经核对就宣称 alpha 已合并。
- SDF 参数目前与内置 shader 绑定，发布前给出参数枚举和公式及参考 shader；普通三角形接口不能自动保证圆角、边框、阴影保真。
- span/string_view 只在调用期间有效。异步 GPU 提交必须在返回前复制所需 CPU 数据，并由后端保持 GPU 资源寿命。

## 5. 帧顺序与生命周期

1. 完成布局，取得窗口尺寸和待消费 dirty 状态。
2. 收集有序绘制命令并准备资源；几何与位图交错顺序必须保持，不能跨透明绘制重排。
3. `BeginFrame` 成功后执行绘制，再 `EndFrame`。
4. 中途失败调用 `AbortFrame`，不清 dirty；Begin 失败不调用 End。
5. End 成功仅确认本帧提交，不等于物理显示或 GPU idle。保留现有成功提交才清 dirty 的原则。
6. 所有接口在 UI 线程调用，禁止重入修改 UI；未来排队接口独立设计，不要求消费者使用内部 Dispatcher。
7. 停止调度 → 释放库持有的后端纹理 → Shutdown → 销毁后端 → 销毁窗口。初始化失败也回滚部分资源；清理不得抛异常。

接口边界捕获宿主异常并转换为错误，日志记录窗口与阶段。首次版本不提供跨编译器稳定 C ABI；虚接口及 STL 类型需匹配工具链，DLL 导出另行明确。

## 6. 迁移步骤

| 阶段 | 工作 | 完成标准 |
|---|---|---|
| P0 | 冻结公共类型、注入时机、资源/提交协议，创建 fake 后端 | 无第三方头即可编译消费者 |
| P1 | 抽离 CPU 资源与后端上传，迁移文本、图片、图标及能力查询 | 外部模式无内部 GPU 创建或窗口 claim |
| P2 | 统一每窗口后端调度，迁移 SDL fallback，包装 CommandBuffer | 默认 GPU/fallback 回归通过，失败事务完整 |
| P3 | 提供真实外部参考实现及安装消费者示例 | 外部实现可完整显示基本控件、文本、图片与裁剪 |

涉及 `RenderSystem`、`RenderContext`、`WindowRenderState`、资源管理器、各资源渲染器、Application/Factory 与 CMake。可分步提交，但不能将仅能记录调用的 fake 后端当作已完成外部渲染支持。

## 7. 验收

- 公共头独立编译与架构门禁通过；安装后消费者无需引用 src 或第三方头。
- 外部实现创建窗口前安装，确认内部 SDL GPU/fallback 设备初始化、claim、present 均未发生。
- 多窗口实例隔离，重复 Shutdown、初始化失败、资源上传失败和窗口关闭均无泄漏。
- 验证 Begin/Draw/End 各阶段失败的 Abort 与 dirty 行为，以及异常边界。
- 参考后端验证几何/位图交错、中文文本、图标、透明度、圆角、滚动裁剪和 DPI resize。
- 未配置外部实现时保持现有行为，运行相关单元、生命周期和截图回归。

宿主自有窗口、宿主帧循环、外部纹理导入与多线程渲染作为后续独立扩展；本方案首先完成可公开实现、可替换的渲染后端边界。