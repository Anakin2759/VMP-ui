# VMP-ui 锚点系统使用指南

## 概述

锚点系统(Anchor System)受 QML 启发,允许组件相对于父组件或兄弟组件进行定位和自动调整大小。当窗口或父组件大小改变时,使用锚点的子组件会自动重新计算位置和大小。

## 核心概念

### 1. 锚点线(Anchor Lines)
每个组件有 7 条可用的锚点线:
- **水平**: `Left`, `Right`, `HorizontalCenter`
- **垂直**: `Top`, `Bottom`, `VerticalCenter`, `Baseline`

### 2. 锚点目标(Anchor Target)
锚点可以绑定到:
- **Parent()** - 父组件
- **Sibling(entity)** - 兄弟组件

### 3. 双边约束决定尺寸
- 同时锚定左右边 → 自动计算宽度
- 同时锚定上下边 → 自动计算高度
- 单边锚定 → 使用声明的尺寸

## 常见用法

### Fill 填充父组件
```cpp
// 填充整个父组件(带边距)
component | AnchorFill(24.0F);

// 等价于:
component | ui::chains::Chain{[](ui::entity e) {
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Left, ui::AnchorTarget::Parent(), 24.0F);
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Right, ui::AnchorTarget::Parent(), -24.0F);
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Top, ui::AnchorTarget::Parent(), 24.0F);
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Bottom, ui::AnchorTarget::Parent(), -24.0F);
}};
```

### 边栏布局
```cpp
// 左侧边栏: 固定宽度200,垂直填充
const auto sidebar = ui::factory::CreateVBoxLayout("sidebar");
sidebar | Size(200.0F, 0.0F) |
    AnchorLeft() |  // 左边锚定到父组件左边
    ui::chains::Chain{[](ui::entity e) {
        // 上下边锚定,高度自动
        (void)ui::layout::SetAnchor(e, ui::AnchorLine::Top, ui::AnchorTarget::Parent(), 0.0F);
        (void)ui::layout::SetAnchor(e, ui::AnchorLine::Bottom, ui::AnchorTarget::Parent(), 0.0F);
    }};

// 主内容区: 锚定到sidebar右边,填充剩余空间
const auto content = ui::factory::CreateVBoxLayout("content");
content | ui::chains::Chain{[sidebar](ui::entity e) {
    // 左边锚定到sidebar的右边
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Left, 
        ui::AnchorTarget::Sibling(sidebar), ui::AnchorLine::Right, 0.0F);
    // 右边锚定到父组件
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Right, ui::AnchorTarget::Parent(), 0.0F);
    // 上下边锚定
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Top, ui::AnchorTarget::Parent(), 0.0F);
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Bottom, ui::AnchorTarget::Parent(), 0.0F);
}};
```

### 居中组件
```cpp
// 水平垂直居中
component | AnchorCenterIn(0.0F, 0.0F);

// 带偏移的居中
component | AnchorCenterIn(10.0F, -5.0F);  // 向右10px,向上5px
```

### 跟随兄弟组件
```cpp
// label2 在 label1 右边 10px 处
label2 | ui::chains::Chain{[label1](ui::entity e) {
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Left, 
        ui::AnchorTarget::Sibling(label1), ui::AnchorLine::Right, 10.0F);
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Top, 
        ui::AnchorTarget::Sibling(label1), ui::AnchorLine::Top, 0.0F);
}};
```

## 重要规则

### 1. 锚点优先级高于Size
当组件同时设置了锚点和显式尺寸时:
- **双边锚定** → 忽略显式尺寸,由锚点决定
- **单边锚定** → 使用显式尺寸

```cpp
// 宽度由锚点决定(忽略Size中的100.0F)
component | Size(100.0F, 50.0F) |
    AnchorLeft() | AnchorRight();  // 左右锚定 → 宽度自动

// 宽度使用显式值100.0F
component | Size(100.0F, 50.0F) |
    AnchorLeft();  // 只锚定左边 → 使用显式宽度
```

### 2. 锚点与Flex布局互斥
- 有锚点的组件不参与父容器的Flex布局
- 锚点组件不占用Flex槽位

```cpp
const auto container = ui::factory::CreateHBoxLayout("container");

const auto child1 = ui::factory::CreateButton("A", "btnA");
child1 | SizePolicy(ui::policies::Size::H_EXPANDING);  // 参与Flex布局

const auto child2 = ui::factory::CreateButton("B", "btnB");
child2 | AnchorRight();  // 使用锚点,不参与Flex布局

container | AddChild(child1) | AddChild(child2);
// child1会占据可用空间,child2固定在右边
```

### 3. 避免循环依赖
系统会在设置时拒绝明显的循环:
```cpp
// ❌ 错误: A依赖B, B依赖A (会被拒绝)
(void)ui::layout::SetAnchor(A, ui::AnchorLine::Left, 
    ui::AnchorTarget::Sibling(B), ui::AnchorLine::Right, 0.0F);
(void)ui::layout::SetAnchor(B, ui::AnchorLine::Left, 
    ui::AnchorTarget::Sibling(A), ui::AnchorLine::Right, 0.0F);
```

### 4. 兄弟锚点必须同父
锚定到兄弟组件时,两者必须有相同的父组件:
```cpp
// ✅ 正确: child1和child2是兄弟
parent | AddChild(child1) | AddChild(child2);
child2 | ui::chains::Chain{[child1](ui::entity e) {
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Left, 
        ui::AnchorTarget::Sibling(child1), ui::AnchorLine::Right, 5.0F);
}};

// ❌ 错误: otherChild不是child1的兄弟
otherParent | AddChild(otherChild);
otherChild | ui::chains::Chain{[child1](ui::entity e) {
    // 会失败: 不同父组件
    (void)ui::layout::SetAnchor(e, ui::AnchorLine::Left, 
        ui::AnchorTarget::Sibling(child1), ui::AnchorLine::Right, 5.0F);
}};
```

## 性能考虑

### 拓扑排序优化
- 锚点系统使用 Kahn 拓扑排序算法
- 自动处理依赖顺序,无需手动排序
- 支持深度依赖链(已测试50层)
- 迭代实现,无栈溢出风险

### 最佳实践
1. **尽量使用Parent锚点** - 比Sibling锚点更快
2. **避免复杂依赖网** - 简单的依赖链性能更好
3. **合理使用Flex布局** - 简单场景用Flex,复杂定位用锚点

## 调试技巧

### 检查锚点诊断
```cpp
auto& anchorsComp = registry.get<components::Anchors>(entity);
if (anchorsComp.lastDiagnostic == ui::AnchorDiagnostic::TargetLost) {
    ui::log::Warn("Anchor target was destroyed");
}
```

### 常见诊断码
- `TargetLost` - 锚点目标被销毁或移动到其他父组件
- `CyclicDependency` - 检测到循环依赖

## 完整示例

参见 `example/ui_sample_demo/main.cpp` 中的完整锚点布局演示。

## 更多信息

- 设计文档: `docs/architecture/change-qt-quick-anchors-20260921.md`
- 实现细节: `src/systems/AnchorSolver.cpp`
- API文档: `include/ui/api/Layout.hpp`
