# 原始键盘事件公开 API 规划

- 状态：TODO
- 创建日期：2026-10-12
- 范围：为外部消费者提供完整的原始键盘事件监听与处理能力。

## 1. 背景

当前库通过 `include/ui/api/Shortcut.hpp` 提供快捷键注册能力，可处理非重复的按键按下事件，但尚未公开原始键盘事件监听接口。

内部 `InteractionSystem` 已将 SDL3 的键盘事件转换为 `RawKeyInput`，但该事件目前属于内部实现，外部代码无法直接订阅。

## 2. 目标

增加稳定、与 SDL/EnTT/Dispatcher 实现解耦的公共键盘事件 API，使库使用者能够监听并处理：

- 按键按下（KeyDown）
- 按键释放（KeyUp）
- 按键重复（Repeat）
- SDL 虚拟键码
- 物理扫描码
- 修饰键状态
- 事件所属窗口
- 事件是否已被消费

## 3. 建议的公共接口能力

建议在 `include/ui/api/Keyboard.hpp` 中定义独立的公共数据类型和订阅接口，至少包括：

- `KeyboardEvent`：自包含的键盘事件数据结构，不暴露 `SDL_KeyboardEvent`。
- `KeyboardEventType`：区分按下、释放和重复事件，或通过字段表达重复状态。
- `KeyCode`：虚拟键码。
- `ScanCode`：物理扫描码。
- `Modifier`：Shift、Ctrl、Alt、GUI 等修饰键掩码。
- `WindowId`：事件来源窗口标识。
- `KeyboardCallback`：接收 `const KeyboardEvent&` 的回调类型。
- `OnKeyboardEvent(...)` / `OnKeyDown(...)` / `OnKeyUp(...)`：返回可断开的连接对象。
- 明确的事件消费机制，例如回调返回 `bool` 或事件提供 `Consume()`。

具体命名和 ABI 形式需在实现前结合现有 `include/ui/api/Event.hpp` 的 `EventConnection` 设计确定。

## 4. 处理链路

```text
SDL_EVENT_KEY_DOWN / SDL_EVENT_KEY_UP
    -> InteractionSystem
    -> 内部键盘事件
    -> 公共键盘事件桥接
    -> 外部注册回调
```

需要明确回调执行时机：同步分发或下一帧队列分发；并确保与现有文本输入、快捷键、焦点导航系统的执行顺序兼容。

## 5. 设计约束

- 公共头文件不得依赖 EnTT、内部 Dispatcher 或 SDL 事件结构。
- 兼容现有 `ui::shortcut` API，不改变快捷键匹配语义。
- 明确 KeyDown、KeyUp、Repeat 与文本输入事件之间的边界。
- 支持 Runtime 生命周期：订阅连接在 Runtime 销毁后安全断开。
- 明确多 Runtime 场景下事件路由，避免使用无法隔离的全局监听状态。
- 回调异常、重入、注销自身和跨线程调用行为需要有明确约束。
- 补充公共头自包含检查、API 测试和 SDL 事件驱动集成测试。

## 6. 待办拆分

- [ ] 盘点现有 `RawKeyInput`、`TextInputSystem`、`FocusNavigationSystem` 和 `ShortcutSystem` 的事件顺序。
- [ ] 确定公共事件结构、键码类型、修饰键类型和消费语义。
- [ ] 确定订阅连接的 Runtime 归属及多 Runtime 行为。
- [ ] 新增公共键盘 API 和内部桥接实现。
- [ ] 增加 KeyDown、KeyUp、Repeat、修饰键、扫描码和窗口 ID 测试。
- [ ] 增加回调注销、Runtime 销毁、重入及异常行为测试。
- [ ] 更新公共头文件自包含门禁和安装消费者验证。
- [ ] 更新 API 文档与示例。

## 7. 验收标准

- 外部程序仅包含公共头文件即可注册和注销原始键盘事件监听器。
- KeyDown、KeyUp 和 Repeat 行为可被测试稳定复现。
- 回调能够获得虚拟键码、扫描码、修饰键和窗口 ID。
- 现有快捷键、文本编辑、焦点导航行为无回归。
- 公共头不泄漏 SDL、EnTT 或内部 Dispatcher 类型。
- Debug/Release、PCH 开启/关闭及安装消费者验证通过。
