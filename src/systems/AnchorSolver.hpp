/**
 * ************************************************************************
 *
 * @file AnchorSolver.hpp
 * @author AnakinLiu (azrael2759@qq.com)
 * @date 2026-11-04
 * @version 0.1
 * @brief QML 风格锚点约束求解器
 *
 * 负责在 Yoga Flex 计算之后，按 parent/sibling 约束图求解锚点实体的
 * Position / Size。Anchor 节点不参与父 Flex 排列，其几何由本求解器决定。
 *
 * ************************************************************************
 * @copyright Copyright (c) 2026 AnakinLiu
 * For study and research only, no reprinting.
 * ************************************************************************
 */
#pragma once

#include <entt/entt.hpp>
#include <vector>

namespace ui
{
class Registry;
}

namespace ui::systems
{

/**
 * @brief QML 风格锚点几何求解器
 *
 * 求解范围为一个布局 root 下的所有带 components::Anchors 的实体。求解顺序
 * 由 anchor 依赖关系递归决定，因此与实体插入顺序无关。
 */
class AnchorSolver
{
   public:
    explicit AnchorSolver(Registry& registry) : m_registry(&registry) {}

    /// 重新绑定注册表（LayoutSystem 移动构造/赋值时使用）。
    void rebind(Registry& registry) noexcept { m_registry = &registry; }

    /**
     * @brief 求解 root 下所有锚点实体的几何。
     * @param root 布局根实体（带 RootTag）。
     * @return 本帧几何发生变化、需要标记渲染脏的实体列表。
     */
    [[nodiscard]] std::vector<entt::entity> solve(entt::entity root);

   private:
    Registry* m_registry = nullptr;
};

}  // namespace ui::systems
