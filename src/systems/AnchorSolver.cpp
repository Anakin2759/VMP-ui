#include "AnchorSolver.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "common/Tags.hpp"
#include "common/Types.hpp"
#include "common/components/Layout.hpp"
#include "ui/Anchors.hpp"
#include "utils/Registry.hpp"

namespace ui::systems
{
namespace
{

constexpr int MAX_HIERARCHY_DEPTH = 1000;
constexpr float HALF = 0.5F;
constexpr float DOUBLE = 2.0F;

/// 读取实体某条 anchor line 在其自身坐标系中的位置。
[[nodiscard]] float LineValue(Registry& registry, entt::entity entity, AnchorLine line, bool parentLocal)
{
    const auto* position = registry.try_get<components::Position>(entity);
    const auto* size = registry.try_get<components::Size>(entity);
    if (position == nullptr || size == nullptr)
    {
        return 0.0F;
    }

    const float x = parentLocal ? 0.0F : position->value.x();
    const float y = parentLocal ? 0.0F : position->value.y();

    switch (line)
    {
        case AnchorLine::Left:
            return x;
        case AnchorLine::Right:
            return x + size->size.x();
        case AnchorLine::HorizontalCenter:
            return x + (size->size.x() * HALF);
        case AnchorLine::Top:
            return y;
        case AnchorLine::Bottom:
            return y + size->size.y();
        case AnchorLine::VerticalCenter:
            return y + (size->size.y() * HALF);
        case AnchorLine::Baseline:
        {
            const auto* anchors = registry.try_get<components::Anchors>(entity);
            return y + (anchors != nullptr ? anchors->value.baselineOffset : 0.0F);
        }
    }

    return y;
}

/// 将 AnchorTarget 解析为内部实体；parent 目标解析为当前实体的父节点。
[[nodiscard]] entt::entity ResolveTarget(Registry& registry, entt::entity source, const AnchorTarget& target)
{
    if (target.sibling.has_value())
    {
        return static_cast<entt::entity>(*target.sibling);
    }

    const auto* hierarchy = registry.try_get<components::Hierarchy>(source);
    return hierarchy != nullptr ? hierarchy->parent : entt::null;
}

/// 统一裁剪 anchor 派生尺寸与用于定位的有效尺寸，保证非负有限。
[[nodiscard]] float ClampSize(const components::Size& sizeComp, float value, bool horizontal)
{
    const float minValue = horizontal ? sizeComp.minSize.x() : sizeComp.minSize.y();
    const float maxValue = horizontal ? sizeComp.maxSize.x() : sizeComp.maxSize.y();
    float result = std::isfinite(value) ? value : 0.0F;
    result = std::max(0.0F, result);

    if (minValue > 0.0F)
    {
        result = std::max(result, minValue);
    }
    if (maxValue < FLT_MAX)
    {
        result = std::min(result, maxValue);
    }

    return std::isfinite(result) ? std::max(0.0F, result) : 0.0F;
}

/// 解析某条 edge line 实际使用的 margin：显式 side margin 优先于统一 margins。
[[nodiscard]] float ResolveMargin(const AnchorSet& anchors, AnchorLine line, float fallback)
{
    switch (line)
    {
        case AnchorLine::Left:
            return anchors.leftMargin.value_or(anchors.margins.left != 0.0F ? anchors.margins.left : fallback);
        case AnchorLine::Right:
            return anchors.rightMargin.value_or(anchors.margins.right != 0.0F ? anchors.margins.right : fallback);
        case AnchorLine::Top:
            return anchors.topMargin.value_or(anchors.margins.top != 0.0F ? anchors.margins.top : fallback);
        case AnchorLine::Bottom:
            return anchors.bottomMargin.value_or(anchors.margins.bottom != 0.0F ? anchors.margins.bottom : fallback);
        default:
            return fallback;
    }
}

/// 单轴求解结果：位置与尺寸。QML 语义下双边约束决定尺寸，其余情况保留声明/隐式尺寸。
struct AxisSolution
{
    float position = 0.0F;
    float size = 0.0F;
    bool hasBinding = false;
};

[[nodiscard]] AxisSolution SolveAxis(const std::optional<float>& leading, const std::optional<float>& trailing,
                                     const std::optional<float>& center, const std::optional<float>& baseline,
                                     Vec2 effectiveSize, const AnchorSet& anchors, const components::Size& sizeComp,
                                     bool horizontal)
{
    const float effective = horizontal ? effectiveSize.x() : effectiveSize.y();
    AxisSolution result{.size = effective};
    if (leading && trailing)
    {
        result.position = *leading;
        result.size = ClampSize(sizeComp, *trailing - *leading, horizontal);
    }
    else if (leading && center)
    {
        result.position = *leading;
        result.size = ClampSize(sizeComp, DOUBLE * (*center - *leading), horizontal);
    }
    else if (trailing && center)
    {
        result.size = ClampSize(sizeComp, DOUBLE * (*trailing - *center), horizontal);
        result.position = *trailing - result.size;
    }
    else if (!horizontal && baseline.has_value())
    {
        result.position = *baseline - anchors.baselineOffset;
    }
    else if (center)
    {
        result.position = *center - (effective * HALF);
    }
    else if (leading)
    {
        result.position = *leading;
    }
    else if (trailing)
    {
        result.position = *trailing - effective;
    }

    result.hasBinding = leading.has_value() || trailing.has_value() || center.has_value() || baseline.has_value();
    return result;
}

/// 校验每条 binding 的目标是否有效；返回是否存在失效目标。
[[nodiscard]] bool RefreshBindingValidity(Registry& registry, entt::entity entity, AnchorSet& anchors,
                                          entt::entity parent)
{
    bool targetLost = false;
    for (std::size_t lineIndex = 0; lineIndex < anchors.bindings.size(); ++lineIndex)
    {
        const auto& binding = anchors.bindings.at(lineIndex);
        bool valid = false;
        if (binding.has_value())
        {
            const entt::entity target = ResolveTarget(registry, entity, binding->target);
            valid = registry.valid(target) && target != entity && target != entt::null;
            if (valid && binding->target.sibling.has_value())
            {
                const auto* targetHierarchy = registry.try_get<components::Hierarchy>(target);
                valid = targetHierarchy != nullptr && targetHierarchy->parent == parent;
            }
        }
        anchors.unresolved.at(lineIndex) = binding.has_value() && !valid;
        targetLost = targetLost || (binding.has_value() && !valid);
    }
    return targetLost;
}

/// 按单个轴应用求解结果；无有效 binding 时回退到声明/隐式尺寸。
/// LineResolver 为 targetLine 回调类型，避免热路径上构造 std::function。
template <typename LineResolver>
void ApplyAxis(int axis, const LineResolver& targetLine, const components::Size& sizeComp, const AnchorSet& anchors,
               Vec2 effectiveSize, Vec2& position, Vec2& size)
{
    if (axis == 0)
    {
        const auto solution = SolveAxis(targetLine(AnchorLine::Left), targetLine(AnchorLine::Right),
                                        targetLine(AnchorLine::HorizontalCenter), std::nullopt, effectiveSize, anchors,
                                        sizeComp, true);
        position.x() = solution.hasBinding ? solution.position : position.x();
        size.x() = solution.hasBinding ? solution.size : effectiveSize.x();
        return;
    }

    const auto solution =
        SolveAxis(targetLine(AnchorLine::Top), targetLine(AnchorLine::Bottom), targetLine(AnchorLine::VerticalCenter),
                  targetLine(AnchorLine::Baseline), effectiveSize, anchors, sizeComp, false);
    position.y() = solution.hasBinding ? solution.position : position.y();
    size.y() = solution.hasBinding ? solution.size : effectiveSize.y();
}

/// 单边/中心约束可用的有效尺寸：声明尺寸优先，其次是 implicit size。
[[nodiscard]] Vec2 EffectiveSize(Registry& registry, entt::entity entity, const components::Size& sizeComp)
{
    const auto* implicit = registry.try_get<components::ImplicitSize>(entity);
    const float intrinsicWidth =
        (implicit != nullptr && implicit->hasWidth) ? implicit->value.x() : sizeComp.size.x();
    const float intrinsicHeight =
        (implicit != nullptr && implicit->hasHeight) ? implicit->value.y() : sizeComp.size.y();
    const float declaredWidth = sizeComp.hasDeclaredWidth ? sizeComp.declaredSize.x() : intrinsicWidth;
    const float declaredHeight = sizeComp.hasDeclaredHeight ? sizeComp.declaredSize.y() : intrinsicHeight;
    return Vec2{ClampSize(sizeComp, declaredWidth, true), ClampSize(sizeComp, declaredHeight, false)};
}

[[nodiscard]] entt::entity FindRoot(Registry& registry, entt::entity entity)
{
    entt::entity current = entity;
    for (int depth = 0; depth < MAX_HIERARCHY_DEPTH && registry.valid(current); ++depth)
    {
        if (registry.any_of<components::RootTag>(current))
        {
            return current;
        }

        const auto* hierarchy = registry.try_get<components::Hierarchy>(current);
        if (hierarchy == nullptr || hierarchy->parent == entt::null)
        {
            break;
        }
        current = hierarchy->parent;
    }

    return entt::null;
}

using AnchorView =
    decltype(std::declval<Registry&>().view<components::Anchors, components::Position, components::Size>());

/// 单个轴的锚点求解上下文：使用拓扑排序 + 迭代求解，避免递归调用链。
class AxisSolveContext
{
   public:
    AxisSolveContext(Registry& registry, entt::entity root, int axis, std::vector<entt::entity>& changed)
        : m_registry(&registry),
          m_root(root),
          m_axis(axis),
          m_changed(&changed),
          m_view(registry.view<components::Anchors, components::Position, components::Size>())
    {
    }

    /// 使用 Kahn 拓扑排序算法迭代求解所有实体
    void solveAll()
    {
        // 1. 收集实体并构建依赖图
        DependencyGraph graph = buildDependencyGraph();

        // 2. 拓扑排序求解
        std::vector<entt::entity> sortedEntities = topologicalSort(graph);

        // 3. 按拓扑顺序求解实体
        for (const entt::entity entity : sortedEntities)
        {
            if (m_registry->valid(entity) && !m_solved.contains(entity))
            {
                solveEntity(entity);
            }
        }

        // 4. 处理未被拓扑排序覆盖的实体（循环依赖）
        for (const entt::entity entity : graph.entities)
        {
            if (!m_solved.contains(entity) && m_registry->valid(entity))
            {
                solveEntity(entity);
            }
        }
    }

   private:
    struct DependencyGraph
    {
        std::vector<entt::entity> entities;
        std::unordered_map<entt::entity, std::vector<entt::entity>> dependents;
        std::unordered_map<entt::entity, std::size_t> inDegree;
    };

    /// 构建依赖图
    [[nodiscard]] DependencyGraph buildDependencyGraph() const
    {
        DependencyGraph graph;

        // 收集所有实体
        for (const entt::entity entity : m_view)
        {
            if (FindRoot(*m_registry, entity) == m_root)
            {
                graph.entities.push_back(entity);
            }
        }

        // 固定节点集合与遍历顺序；非求解节点仅提供只读几何，不加入图。
        std::ranges::sort(graph.entities);
        for (const entt::entity entity : graph.entities)
        {
            graph.inDegree[entity] = 0;
            graph.dependents[entity] = {};
        }

        // 入度是本节点尚未求解的依赖数；反向边由依赖目标指向使用者。
        for (const entt::entity entity : graph.entities)
        {
            for (const entt::entity dep : collectDependencies(entity))
            {
                if (graph.inDegree.contains(dep))
                {
                    ++graph.inDegree.at(entity);
                    graph.dependents.at(dep).push_back(entity);
                }
            }
        }

        return graph;
    }

    /// 拓扑排序:返回可以安全求解的顺序
    [[nodiscard]] static std::vector<entt::entity> topologicalSort(const DependencyGraph& graph)
    {
        std::vector<entt::entity> result;
        auto inDegreeWork = graph.inDegree;

        // 收集入度为 0 的实体
        std::vector<entt::entity> queue;
        for (const entt::entity entity : graph.entities)
        {
            if (inDegreeWork[entity] == 0)
            {
                queue.push_back(entity);
            }
        }

        // Kahn 算法
        std::size_t processedIndex = 0;
        while (processedIndex < queue.size())
        {
            const entt::entity current = queue[processedIndex++];
            result.push_back(current);

            // 降低依赖当前实体的其他实体的入度
            for (const entt::entity dependent : graph.dependents.at(current))
            {
                if (--inDegreeWork.at(dependent) == 0)
                {
                    queue.push_back(dependent);
                }
            }
        }

        return result;
    }
    struct Dependencies
    {
        // 水平轴3条线；垂直轴额外包含Baseline，因此最多4个目标。
        std::array<entt::entity, 4> values{};
        std::size_t count = 0;
        std::array<entt::entity, 4>::iterator begin() { return values.begin(); }
        std::array<entt::entity, 4>::iterator end() { return values.begin() + static_cast<std::ptrdiff_t>(count); }
        void push_back(entt::entity value) { values.at(count++) = value; }
    };

    /// 收集实体的所有依赖目标
    [[nodiscard]] Dependencies collectDependencies(entt::entity entity) const
    {
        Dependencies deps;

        if (!m_registry->valid(entity) ||
            !m_registry->all_of<components::Anchors, components::Position, components::Size>(entity))
        {
            return deps;
        }

        const auto& anchorsComp = m_registry->get<components::Anchors>(entity);
        const auto& anchors = anchorsComp.value;

        // 根据当前轴提取相关的 anchor lines
        const std::array<AnchorLine, 3> relevantLines =
            (m_axis == 0) ? std::array{AnchorLine::Left, AnchorLine::Right, AnchorLine::HorizontalCenter}
                          : std::array{AnchorLine::Top, AnchorLine::Bottom, AnchorLine::VerticalCenter};

        for (const AnchorLine line : relevantLines)
        {
            const auto& binding = anchors.get(line);
            if (binding.has_value() && !anchors.isUnresolved(line))
            {
                const entt::entity target = ResolveTarget(*m_registry, entity, binding->target);
                if (m_registry->valid(target) && target != entity && target != entt::null)
                {
                    deps.push_back(target);
                }
            }
        }

        // Baseline 是垂直轴特有的
        if (m_axis == 1)
        {
            const auto& binding = anchors.get(AnchorLine::Baseline);
            if (binding.has_value() && !anchors.isUnresolved(AnchorLine::Baseline))
            {
                const entt::entity target = ResolveTarget(*m_registry, entity, binding->target);
                if (m_registry->valid(target) && target != entity && target != entt::null)
                {
                    deps.push_back(target);
                }
            }
        }

        // 同一轴的多条边可以引用同一目标，但只产生一条拓扑依赖。
        std::ranges::sort(deps);
        deps.count = static_cast<std::size_t>(std::ranges::unique(deps).begin() - deps.begin());
        return deps;
    }

    /// 求解单个实体（非递归版本）
    void solveEntity(entt::entity entity)
    {
        if (!m_registry->valid(entity) ||
            !m_registry->all_of<components::Anchors, components::Position, components::Size>(entity) ||
            FindRoot(*m_registry, entity) != m_root)
        {
            return;
        }

        auto& anchorsComp = m_view.get<components::Anchors>(entity);
        auto& anchors = anchorsComp.value;
        auto& position = m_view.get<components::Position>(entity).value;
        auto& sizeComp = m_view.get<components::Size>(entity);
        auto& size = sizeComp.size;

        const auto* hierarchy = m_registry->try_get<components::Hierarchy>(entity);
        const entt::entity parent = hierarchy != nullptr ? hierarchy->parent : entt::null;
        const bool targetLost = RefreshBindingValidity(*m_registry, entity, anchors, parent);
        if (targetLost && !anchorsComp.targetLostReported)
        {
            anchorsComp.lastDiagnostic = AnchorDiagnostic::TargetLost;
            anchorsComp.targetLostReported = true;
        }

        const Vec2 effectiveSize = EffectiveSize(*m_registry, entity, sizeComp);
        const auto targetLine = [this, entity, &anchors](AnchorLine line) { return lineFor(entity, anchors, line); };

        const float oldX = position.x();
        const float oldY = position.y();
        const float oldW = size.x();
        const float oldH = size.y();

        ApplyAxis(m_axis, targetLine, sizeComp, anchors, effectiveSize, position, size);

        m_solved.insert(entity);

        if (oldX != position.x() || oldY != position.y() || oldW != size.x() || oldH != size.y())
        {
            m_changed->push_back(entity);
        }
    }

    /// 查询目标实体某条 anchor line 的值（非递归版本）
    [[nodiscard]] std::optional<float> lineFor(entt::entity entity, const AnchorSet& anchors, AnchorLine line) const
    {
        const auto& binding = anchors.get(line);
        if (!binding.has_value() || anchors.isUnresolved(line))
        {
            return std::nullopt;
        }

        const entt::entity target = ResolveTarget(*m_registry, entity, binding->target);
        if (!m_registry->valid(target))
        {
            return std::nullopt;
        }

        // 直接读取目标实体的当前值，不再递归求解（拓扑排序保证目标已被求解）
        const bool trailing = line == AnchorLine::Right || line == AnchorLine::Bottom;
        const float margin = ResolveMargin(anchors, line, binding->offset);
        const float sign = trailing ? -1.0F : 1.0F;
        return LineValue(*m_registry, target, binding->line, !binding->target.sibling.has_value()) + (sign * margin);
    }

    Registry* m_registry = nullptr;
    entt::entity m_root = entt::null;
    int m_axis = 0;
    std::vector<entt::entity>* m_changed = nullptr;
    AnchorView m_view;
    std::unordered_set<entt::entity> m_solved;
};

}  // namespace

std::vector<entt::entity> AnchorSolver::solve(entt::entity root)
{
    std::vector<entt::entity> changed;
    if (!m_registry->valid(root))
    {
        return changed;
    }

    // 每个轴单独求解，避免水平/垂直约束互相覆盖彼此的中间结果。
    for (const int axis : {0, 1})
    {
        AxisSolveContext context(*m_registry, root, axis, changed);
        context.solveAll();  // 使用拓扑排序迭代求解，替代递归
    }

    std::ranges::sort(changed);
    const auto duplicateEnd = std::ranges::unique(changed).begin();
    changed.erase(duplicateEnd, changed.end());
    return changed;
}

}  // namespace ui::systems
