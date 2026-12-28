#include <gtest/gtest.h>
#include "common/Tags.hpp"
#include "common/components/Layout.hpp"
#include "systems/AnchorDependencyIndex.hpp"
#include "systems/AnchorSolver.hpp"
#include "utils/Registry.hpp"

namespace ui::tests
{
TEST(AnchorPerformanceContracts, FourDistinctVerticalDependenciesAreBounded)
{
    Registry registry;
    const auto root = registry.create();
    registry.emplace<components::RootTag>(root);
    registry.emplace<components::Position>(root);
    registry.emplace<components::Size>(root).size = {800, 600};
    const auto child = registry.create();
    registry.emplace<components::Hierarchy>(child).parent = root;
    registry.emplace<components::Position>(child);
    registry.emplace<components::Size>(child).size = {20, 20};
    registry.emplace<components::Anchors>(child);
    // 直接写 ECS 覆盖理论最大值；公共API会拒绝这些互斥约束组合。
    for (const auto line : {AnchorLine::Top, AnchorLine::Bottom, AnchorLine::VerticalCenter, AnchorLine::Baseline})
    {
        const auto target = registry.create();
        registry.emplace<components::Hierarchy>(target).parent = root;
        registry.emplace<components::Position>(target);
        registry.emplace<components::Size>(target).size = {40, 40};
        registry.emplace<components::Anchors>(target).value = AnchorSet::Fill();
        registry.get<components::Anchors>(child).value.set(line, AnchorTarget::Sibling(static_cast<ui::entity>(target)));
    }
    systems::AnchorSolver solver(registry);
    EXPECT_NO_THROW((void)solver.solve(root));
    EXPECT_FLOAT_EQ(registry.get<components::Size>(child).size.y(), 600);
    EXPECT_TRUE(solver.solve(root).empty());
}

TEST(AnchorPerformanceContracts, RootMembershipUniqueAndQueriesStableUntilRebuild)
{
    Registry registry;
    const auto root = registry.create();
    registry.emplace<components::RootTag>(root);
    for (int i = 0; i < 128; ++i)
    {
        const auto entity = registry.create();
        registry.emplace<components::Hierarchy>(entity).parent = root;
        registry.emplace<components::Position>(entity);
        registry.emplace<components::Size>(entity);
        registry.emplace<components::Anchors>(entity).value = AnchorSet::Fill();
    }
    systems::AnchorDependencyIndex index;
    index.Rebuild(registry);
    const auto* members = index.AnchorsOfRoot(root);
    ASSERT_NE(members, nullptr);
    EXPECT_EQ(members->size(), 128U);
    ASSERT_NE(index.DependentsOf(root), nullptr);
    EXPECT_EQ(index.DependentsOf(root)->size(), 128U);
    EXPECT_TRUE(index.HasAnchors(root));
    EXPECT_EQ(index.AnchorsOfRoot(root), members);
    index.Rebuild(registry);
    EXPECT_EQ(index.AnchorsOfRoot(root)->size(), 128U);
    index.Clear();
    EXPECT_EQ(index.AnchorsOfRoot(root), nullptr);
}
}  // namespace ui::tests