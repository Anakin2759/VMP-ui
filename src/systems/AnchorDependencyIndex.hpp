/**
 * ************************************************************************
 *
 * @file AnchorDependencyIndex.hpp
 * @author AnakinLiu (azrael2759@qq.com)
 * @date 2026-11-04
 * @version 0.1
 * @brief 锚点依赖反向索引
 *
 * 记录 target -> dependents 与 layout root -> anchor nodes 两类关系，
 * 用于目标失效时快速定位受影响节点，以及跳过没有锚点的 root。
 *
 * ************************************************************************
 * @copyright Copyright (c) 2026 AnakinLiu
 * For study and research only, no reprinting.
 * ************************************************************************
 */
#pragma once

#include <entt/entt.hpp>
#include <unordered_map>
#include <vector>

namespace ui
{
class Registry;
}

namespace ui::systems
{

/**
 * @brief 锚点依赖反向索引
 *
 * 由 AnchorSolver 所在布局帧重建；索引失效时只影响性能与诊断，
 * 不影响求解正确性（solver 仍按 binding 递归解析）。
 */
class AnchorDependencyIndex
{
   public:
    /// 基于当前注册表重建全部索引。
    void Rebuild(ui::Registry& registry);

    void Clear() noexcept;

    /// 返回直接依赖 target 的锚点源实体；不存在时返回 nullptr。
    [[nodiscard]] const std::vector<entt::entity>* DependentsOf(entt::entity target) const;

    /// 返回 root 布局树中带锚点的实体；不存在时返回 nullptr。
    [[nodiscard]] const std::vector<entt::entity>* AnchorsOfRoot(entt::entity root) const;

    [[nodiscard]] bool HasAnchors(entt::entity root) const;

    [[nodiscard]] bool Empty() const noexcept { return m_anchorsByRoot.empty(); }

   private:
    std::unordered_map<entt::entity, std::vector<entt::entity>> m_dependents;
    std::unordered_map<entt::entity, std::vector<entt::entity>> m_anchorsByRoot;
};

}  // namespace ui::systems
