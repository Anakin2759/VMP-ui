#include "AnchorDependencyIndex.hpp"

#include <algorithm>

#include "common/Tags.hpp"
#include "common/components/Layout.hpp"
#include "utils/Registry.hpp"

namespace ui::systems
{
namespace
{

constexpr int MAX_HIERARCHY_DEPTH = 1000;

[[nodiscard]] entt::entity findRoot(Registry& registry, entt::entity entity)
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

void pushUnique(std::vector<entt::entity>& values, entt::entity value)
{
    if (std::ranges::find(values, value) == values.end())
    {
        values.push_back(value);
    }
}

}  // namespace

void AnchorDependencyIndex::Clear() noexcept
{
    m_dependents.clear();
    m_anchorsByRoot.clear();
}

void AnchorDependencyIndex::Rebuild(ui::Registry& registry)
{
    Clear();

    auto view = registry.view<components::Anchors, components::Position, components::Size>();
    for (const entt::entity source : view)
    {
        const entt::entity root = findRoot(registry, source);
        if (root != entt::null)
        {
            // view 中每个源实体恰好出现一次，无需扫描已有 root 成员。
            m_anchorsByRoot[root].push_back(source);
        }

        const auto& anchors = view.get<components::Anchors>(source).value;
        const auto* hierarchy = registry.try_get<components::Hierarchy>(source);
        const entt::entity parent = hierarchy != nullptr ? hierarchy->parent : entt::null;

        for (const auto& binding : anchors.bindings)
        {
            if (!binding.has_value())
            {
                continue;
            }

            const entt::entity target =
                binding->target.sibling.has_value()
                    ? static_cast<entt::entity>(*binding->target.sibling)
                    : parent;
            if (target == entt::null || target == source)
            {
                continue;
            }
            pushUnique(m_dependents[target], source);
        }
    }
}

const std::vector<entt::entity>* AnchorDependencyIndex::DependentsOf(entt::entity target) const
{
    const auto iterator = m_dependents.find(target);
    return iterator != m_dependents.end() ? &iterator->second : nullptr;
}

const std::vector<entt::entity>* AnchorDependencyIndex::AnchorsOfRoot(entt::entity root) const
{
    const auto iterator = m_anchorsByRoot.find(root);
    return iterator != m_anchorsByRoot.end() ? &iterator->second : nullptr;
}

bool AnchorDependencyIndex::HasAnchors(entt::entity root) const
{
    return m_anchorsByRoot.contains(root);
}

}  // namespace ui::systems
