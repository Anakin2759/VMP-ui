#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <limits>
#include <vector>

#include "common/Events.hpp"
#include "common/GlobalContext.hpp"
#include "common/Tags.hpp"
#include "common/components/Layout.hpp"
#include "src/core/UiRuntime.hpp"
#include "src/core/UiRuntimeScope.hpp"
#include "src/core/SystemManager.hpp"
#include "src/helper/Helper.hpp"
#include "systems/AnchorDependencyIndex.hpp"
#include "systems/AnchorSolver.hpp"
#include "ui/api/Hierarchy.hpp"
#include "ui/api/Factory.hpp"
#include "ui/api/Layout.hpp"

namespace ui::tests
{
namespace
{

class AnchorsTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        m_scope = std::make_unique<UiRuntimeScope>(m_runtime);
        m_systems = std::make_unique<SystemManager>(&m_runtime);
        m_systems->registerAllHandlers();
    }

    void TearDown() override
    {
        m_systems.reset();
        m_scope.reset();
    }

    void calculate()
    {
        auto& frame = m_runtime.ensureContext<globalcontext::FrameContext>();
        frame.stage = globalcontext::FrameStage::LAYOUT;
        frame.layoutUpdateCount = 0;
        m_runtime.dispatcher().trigger(events::UpdateLayout{});
        frame.stage = globalcontext::FrameStage::IDLE;
    }

    ui::entity makeRoot(float width = 400.0F, float height = 300.0F)
    {
        const auto root = factory::CreateVBoxLayout("anchors_root");
        auto& registry = m_runtime.registry();
        registry.emplace<components::RootTag>(root);
        auto& size = registry.get<components::Size>(root);
        size.size = Vec2{width, height};
        size.sizePolicy = policies::Size::FIXED;
        registry.get<components::Position>(root).positionPolicy = policies::Position::FIXED;
        return root;
    }

    ui::entity makeFixedChild(float width = 80.0F, float height = 40.0F)
    {
        const auto child = factory::CreateLabel("child", "anchors_child");
        auto& size = m_runtime.registry().get<components::Size>(child);
        size.size = Vec2{width, height};
        size.sizePolicy = policies::Size::FIXED;
        return child;
    }

    void attach(ui::entity root, ui::entity child)
    {
        hierarchy::AddChild(root, child);
    }

    Registry& registry() { return m_runtime.registry(); }

    UiRuntime m_runtime;
    std::unique_ptr<UiRuntimeScope> m_scope;
    std::unique_ptr<SystemManager> m_systems;
};

TEST_F(AnchorsTest, FillUsesAllParentEdges)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild(20.0F, 30.0F);
    attach(root, child);

    ASSERT_TRUE(layout::SetAnchors(child, ParentAnchors::Fill()).has_value());
    calculate();

    const auto& position = registry().get<components::Position>(child);
    const auto& size = registry().get<components::Size>(child);
    EXPECT_FLOAT_EQ(position.value.x(), 0.0F);
    EXPECT_FLOAT_EQ(position.value.y(), 0.0F);
    EXPECT_FLOAT_EQ(size.size.x(), 400.0F);
    EXPECT_FLOAT_EQ(size.size.y(), 300.0F);
}

TEST_F(AnchorsTest, ParentWithoutAnchorsRemainsReadOnly)
{
    constexpr float ROOT_X = 17.0F;
    constexpr float ROOT_Y = 23.0F;
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);
    registry().get<components::Position>(root).value = Vec2{ROOT_X, ROOT_Y};
    ASSERT_FALSE(registry().all_of<components::Anchors>(root));
    ASSERT_TRUE(layout::SetAnchorFill(child).has_value());

    systems::AnchorSolver solver(registry());
    const auto changed = solver.solve(ui::detail::ToInternal(root));

    EXPECT_EQ(changed, (std::vector{ui::detail::ToInternal(child)}));
    EXPECT_FALSE(registry().all_of<components::Anchors>(root));
    EXPECT_FLOAT_EQ(registry().get<components::Position>(root).value.x(), ROOT_X);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(root).value.y(), ROOT_Y);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(root).size.x(), 400.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(root).size.y(), 300.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.x(), 0.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.y(), 0.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 400.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 300.0F);
}

TEST_F(AnchorsTest, SiblingWithoutAnchorsRemainsReadOnly)
{
    constexpr float TARGET_X = 25.0F;
    constexpr float TARGET_Y = 15.0F;
    const auto root = makeRoot();
    const auto target = makeFixedChild();
    const auto child = makeFixedChild();
    attach(root, target);
    attach(root, child);
    registry().get<components::Position>(target).value = Vec2{TARGET_X, TARGET_Y};
    ASSERT_FALSE(registry().all_of<components::Anchors>(target));
    ASSERT_TRUE(layout::SetAnchorFill(child, AnchorTarget::Sibling(target)).has_value());

    systems::AnchorSolver solver(registry());
    const auto changed = solver.solve(ui::detail::ToInternal(root));

    EXPECT_EQ(changed, (std::vector{ui::detail::ToInternal(child)}));
    EXPECT_FALSE(registry().all_of<components::Anchors>(target));
    EXPECT_FLOAT_EQ(registry().get<components::Position>(target).value.x(), TARGET_X);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(target).value.y(), TARGET_Y);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(target).size.x(), 80.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(target).size.y(), 40.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.x(), TARGET_X);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.y(), TARGET_Y);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 80.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 40.0F);
}

TEST_F(AnchorsTest, DuplicateSiblingDependenciesSolveInOnePass)
{
    // 依赖链逆实体顺序建立，同一目标在每个轴均被引用两次。
    const auto root = makeRoot();
    const auto last = makeFixedChild();
    const auto middle = makeFixedChild();
    const auto first = makeFixedChild();
    attach(root, last);
    attach(root, middle);
    attach(root, first);
    ASSERT_TRUE(layout::SetAnchorFill(first).has_value());
    ASSERT_TRUE(layout::SetAnchorFill(middle, AnchorTarget::Sibling(first)).has_value());
    ASSERT_TRUE(layout::SetAnchorFill(last, AnchorTarget::Sibling(middle)).has_value());

    systems::AnchorSolver solver(registry());
    const auto changed = solver.solve(ui::detail::ToInternal(root));

    EXPECT_EQ(changed.size(), 3U);
    for (const auto child : {first, middle, last})
    {
        EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.x(), 0.0F);
        EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.y(), 0.0F);
        EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 400.0F);
        EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 300.0F);
    }
    EXPECT_TRUE(solver.solve(ui::detail::ToInternal(root)).empty());
}

TEST_F(AnchorsTest, SampleSidebarContentFirstFrameAndResize)
{
    constexpr float INITIAL_WIDTH = 640.0F;
    constexpr float INITIAL_HEIGHT = 480.0F;
    constexpr float RESIZED_WIDTH = 960.0F;
    constexpr float RESIZED_HEIGHT = 720.0F;
    constexpr float SIDEBAR_WIDTH = 200.0F;
    const auto root = makeRoot(INITIAL_WIDTH, INITIAL_HEIGHT);
    const auto sidebar = factory::CreateVBoxLayout("sidebar");
    const auto content = factory::CreateVBoxLayout("content");
    attach(root, sidebar);
    attach(root, content);
    auto& sidebarSize = registry().get<components::Size>(sidebar);
    sidebarSize.size = Vec2{SIDEBAR_WIDTH, 0.0F};
    sidebarSize.declaredSize = sidebarSize.size;
    sidebarSize.hasDeclaredWidth = true;
    sidebarSize.hasDeclaredHeight = true;

    AnchorSet sidebarAnchors;
    sidebarAnchors.set(AnchorLine::Left, AnchorTarget::Parent(), 0.0F);
    sidebarAnchors.set(AnchorLine::Top, AnchorTarget::Parent(), 0.0F);
    sidebarAnchors.set(AnchorLine::Bottom, AnchorTarget::Parent(), 0.0F);
    ASSERT_TRUE(layout::SetAnchors(sidebar, sidebarAnchors).has_value());
    AnchorSet contentAnchors;
    contentAnchors.set(AnchorLine::Left, AnchorTarget::Sibling(sidebar), AnchorLine::Right, 0.0F);
    contentAnchors.set(AnchorLine::Right, AnchorTarget::Parent(), 0.0F);
    contentAnchors.set(AnchorLine::Top, AnchorTarget::Parent(), 0.0F);
    contentAnchors.set(AnchorLine::Bottom, AnchorTarget::Parent(), 0.0F);
    ASSERT_TRUE(layout::SetAnchors(content, contentAnchors).has_value());
    ASSERT_FALSE(registry().all_of<components::Anchors>(root));

    const auto expectGeometry = [&](ui::entity entity, float x, float width, float height)
    {
        EXPECT_FLOAT_EQ(registry().get<components::Position>(entity).value.x(), x);
        EXPECT_FLOAT_EQ(registry().get<components::Position>(entity).value.y(), 0.0F);
        EXPECT_FLOAT_EQ(registry().get<components::Size>(entity).size.x(), width);
        EXPECT_FLOAT_EQ(registry().get<components::Size>(entity).size.y(), height);
    };
    calculate();
    expectGeometry(sidebar, 0.0F, SIDEBAR_WIDTH, INITIAL_HEIGHT);
    expectGeometry(content, SIDEBAR_WIDTH, INITIAL_WIDTH - SIDEBAR_WIDTH, INITIAL_HEIGHT);

    registry().get<components::Size>(root).size = Vec2{RESIZED_WIDTH, RESIZED_HEIGHT};
    utils::MarkLayoutDirty(m_runtime, root);
    calculate();
    expectGeometry(sidebar, 0.0F, SIDEBAR_WIDTH, RESIZED_HEIGHT);
    expectGeometry(content, SIDEBAR_WIDTH, RESIZED_WIDTH - SIDEBAR_WIDTH, RESIZED_HEIGHT);
}

TEST_F(AnchorsTest, CenterUsesMeasuredSizeAndOffsets)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);

    ASSERT_TRUE(layout::SetAnchors(child, ParentAnchors::CenterIn(10.0F, -5.0F)).has_value());
    calculate();

    const auto& position = registry().get<components::Position>(child);
    EXPECT_NEAR(position.value.x(), 170.0F, 0.01F);
    EXPECT_NEAR(position.value.y(), 125.0F, 0.01F);
}

TEST_F(AnchorsTest, EdgeAnchorsRespectInsets)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);

    ParentAnchors anchors;
    anchors.left = 12.0F;
    anchors.top = 18.0F;
    ASSERT_TRUE(layout::SetAnchors(child, anchors).has_value());
    calculate();

    const auto& position = registry().get<components::Position>(child);
    EXPECT_FLOAT_EQ(position.value.x(), 12.0F);
    EXPECT_FLOAT_EQ(position.value.y(), 18.0F);
}

TEST_F(AnchorsTest, ResizeRecalculatesFillAndCenter)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);
    ASSERT_TRUE(layout::SetAnchors(child, ParentAnchors::CenterIn()).has_value());
    calculate();
    EXPECT_NEAR(registry().get<components::Position>(child).value.x(), 160.0F, 0.01F);

    registry().get<components::Size>(root).size = Vec2{600.0F, 500.0F};
    utils::MarkLayoutDirty(m_runtime, root);
    calculate();
    EXPECT_NEAR(registry().get<components::Position>(child).value.x(), 260.0F, 0.01F);
    EXPECT_NEAR(registry().get<components::Position>(child).value.y(), 230.0F, 0.01F);
}

TEST_F(AnchorsTest, CenterAfterFillUsesDeclaredSize)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild(80.0F, 40.0F);
    attach(root, child);
    auto& declared = registry().get<components::Size>(child);
    declared.declaredSize = declared.size;
    declared.hasDeclaredWidth = true;
    declared.hasDeclaredHeight = true;

    ASSERT_TRUE(layout::SetAnchorFill(child).has_value());
    calculate();
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 400.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 300.0F);

    ASSERT_TRUE(layout::SetAnchorCenterIn(child).has_value());
    calculate();

    const auto& position = registry().get<components::Position>(child);
    const auto& size = registry().get<components::Size>(child);
    EXPECT_FLOAT_EQ(size.size.x(), 80.0F);
    EXPECT_FLOAT_EQ(size.size.y(), 40.0F);
    EXPECT_NEAR(position.value.x(), 160.0F, 0.01F);
    EXPECT_NEAR(position.value.y(), 130.0F, 0.01F);
}

TEST_F(AnchorsTest, ClearRestoresFlexLayout)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);
    ASSERT_TRUE(layout::SetAnchors(child, ParentAnchors::Fill()).has_value());
    calculate();
    ASSERT_TRUE(layout::ClearAnchors(child).has_value());
    calculate();

    EXPECT_FALSE(registry().all_of<components::Anchors>(child));
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 400.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 300.0F);
}

TEST_F(AnchorsTest, ClearAnchorsKeepsCurrentDeclaredSize)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild(20.0F, 20.0F);
    attach(root, child);
    ASSERT_TRUE(layout::SetAnchorFill(child).has_value());
    calculate();
    registry().get<components::Size>(child).size = Vec2{55.0F, 35.0F};
    ASSERT_TRUE(layout::ClearAnchors(child).has_value());
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 55.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 35.0F);
}

TEST_F(AnchorsTest, ClearFillRestoresDeclaredSize)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild(80.0F, 40.0F);
    attach(root, child);
    auto& declared = registry().get<components::Size>(child);
    declared.declaredSize = declared.size;
    declared.hasDeclaredWidth = true;
    declared.hasDeclaredHeight = true;
    ASSERT_TRUE(layout::SetAnchorFill(child).has_value());
    calculate();
    ASSERT_TRUE(layout::ClearAnchors(child).has_value());
    calculate();
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 80.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 40.0F);
}

TEST_F(AnchorsTest, ExplicitZeroSizeIsNotReplacedByImplicitSize)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild(0.0F, 0.0F);
    attach(root, child);
    auto& size = registry().get<components::Size>(child);
    size.sizePolicy = policies::Size::FIXED;
    size.declaredSize = Vec2{0.0F, 0.0F};
    size.hasDeclaredWidth = true;
    size.hasDeclaredHeight = true;
    auto& implicit = registry().emplace<components::ImplicitSize>(child);
    implicit.value = Vec2{80.0F, 30.0F};
    implicit.hasWidth = true;
    implicit.hasHeight = true;
    ASSERT_TRUE(layout::SetAnchorCenterIn(child).has_value());
    calculate();
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 0.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 0.0F);
}

TEST_F(AnchorsTest, ImplicitSizeIsSeparateFromDeclaredSize)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild(0.0F, 0.0F);
    attach(root, child);
    registry().emplace<components::ImplicitSize>(child).value = Vec2{80.0F, 30.0F};
    auto& implicit = registry().get<components::ImplicitSize>(child);
    implicit.hasWidth = true;
    implicit.hasHeight = true;
    ASSERT_TRUE(layout::SetAnchorCenterIn(child).has_value());
    calculate();
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 80.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 30.0F);
    EXPECT_NEAR(registry().get<components::Position>(child).value.x(), 160.0F, 0.01F);
    EXPECT_NEAR(registry().get<components::Position>(child).value.y(), 135.0F, 0.01F);
}

TEST_F(AnchorsTest, RejectsConflictingNonFiniteAndInvalidAnchors)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);

    // 同轴 center 与任一 edge 冲突（Qt Quick 语义）。
    AnchorSet centerAndLeft;
    centerAndLeft.set(AnchorLine::HorizontalCenter, AnchorTarget::Parent(), 0.0F);
    centerAndLeft.set(AnchorLine::Left, AnchorTarget::Parent(), 1.0F);
    EXPECT_FALSE(layout::SetAnchors(child, centerAndLeft).has_value());

    AnchorSet centerAndBottom;
    centerAndBottom.set(AnchorLine::VerticalCenter, AnchorTarget::Parent(), 0.0F);
    centerAndBottom.set(AnchorLine::Bottom, AnchorTarget::Parent(), 2.0F);
    EXPECT_FALSE(layout::SetAnchors(child, centerAndBottom).has_value());

    // baseline 与垂直方向 edge 互斥。
    AnchorSet baselineAndTop;
    baselineAndTop.set(AnchorLine::Baseline, AnchorTarget::Parent(), 0.0F);
    baselineAndTop.set(AnchorLine::Top, AnchorTarget::Parent(), 3.0F);
    EXPECT_FALSE(layout::SetAnchors(child, baselineAndTop).has_value());

    // 校验失败不得写入任何状态。
    EXPECT_FALSE(registry().all_of<components::Anchors>(child));

    ParentAnchors nonFinite;
    nonFinite.top = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(layout::SetAnchors(child, nonFinite).has_value());

    EXPECT_FALSE(layout::SetAnchors(ui::null_entity, ParentAnchors::Fill()).has_value());
}

TEST_F(AnchorsTest, NewApiSupportsLineAndZeroCenterOffset)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);

    ASSERT_TRUE(layout::SetAnchor(child, AnchorLine::Left, AnchorTarget::Parent(), 12.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(child, AnchorLine::Top, AnchorTarget::Parent(), 18.0F).has_value());
    calculate();

    EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.x(), 12.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.y(), 18.0F);

    ASSERT_TRUE(layout::SetAnchorCenterIn(child).has_value());
    calculate();
    EXPECT_NEAR(registry().get<components::Position>(child).value.x(), 160.0F, 0.01F);
    EXPECT_NEAR(registry().get<components::Position>(child).value.y(), 130.0F, 0.01F);
}

TEST_F(AnchorsTest, SiblingTargetUsesParentLocalGeometry)
{
    const auto root = makeRoot();
    const auto first = makeFixedChild(40.0F, 20.0F);
    const auto second = makeFixedChild(30.0F, 20.0F);
    attach(root, first);
    attach(root, second);

    ASSERT_TRUE(layout::SetAnchorFill(first).has_value());
    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Left, AnchorTarget::Sibling(first), AnchorLine::Right, 5.0F)
                    .has_value());
    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Top, AnchorTarget::Sibling(first), 0.0F).has_value());
    calculate();

    EXPECT_NEAR(registry().get<components::Position>(second).value.x(), 405.0F, 0.01F);
    EXPECT_NEAR(registry().get<components::Position>(second).value.y(), 0.0F, 0.01F);
}

TEST_F(AnchorsTest, AnchorChildDoesNotOccupyParentFlexSlot)
{
    const auto root = makeRoot();
    const auto anchored = makeFixedChild(50.0F, 20.0F);
    const auto flexChild = makeFixedChild(30.0F, 20.0F);
    attach(root, anchored);
    attach(root, flexChild);

    ASSERT_TRUE(layout::SetAnchor(anchored, AnchorLine::Left, AnchorTarget::Parent(), 10.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(anchored, AnchorLine::Top, AnchorTarget::Parent(), 10.0F).has_value());
    calculate();

    // Anchor 节点退出父 Flex 排列，普通兄弟仍从 Flex 起点开始。
    EXPECT_FLOAT_EQ(registry().get<components::Position>(anchored).value.x(), 10.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(anchored).value.y(), 10.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(flexChild).value.x(), 0.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(flexChild).value.y(), 0.0F);
}

TEST_F(AnchorsTest, AnchorNodeSubtreeStillLaidOut)
{
    const auto root = makeRoot();
    const auto panel = factory::CreateVBoxLayout("anchors_panel");
    attach(root, panel);
    const auto inner = makeFixedChild(80.0F, 40.0F);
    attach(panel, inner);

    ASSERT_TRUE(layout::SetAnchorFill(panel, AnchorTarget::Parent(), 20.0F).has_value());
    calculate();

    const auto& panelPosition = registry().get<components::Position>(panel);
    const auto& panelSize = registry().get<components::Size>(panel);
    EXPECT_FLOAT_EQ(panelPosition.value.x(), 20.0F);
    EXPECT_FLOAT_EQ(panelPosition.value.y(), 20.0F);
    EXPECT_FLOAT_EQ(panelSize.size.x(), 360.0F);
    EXPECT_FLOAT_EQ(panelSize.size.y(), 260.0F);

    // Anchor 节点退出父 Flex 后，其内部子节点仍由 Yoga 计算。
    const auto& innerPosition = registry().get<components::Position>(inner);
    const auto& innerSize = registry().get<components::Size>(inner);
    EXPECT_FLOAT_EQ(innerPosition.value.x(), 0.0F);
    EXPECT_FLOAT_EQ(innerPosition.value.y(), 0.0F);
    EXPECT_FLOAT_EQ(innerSize.size.x(), 80.0F);
    EXPECT_FLOAT_EQ(innerSize.size.y(), 40.0F);
}

TEST_F(AnchorsTest, AnchorSolveDoesNotScheduleExtraLayoutPass)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);

    ASSERT_TRUE(layout::SetAnchorFill(child, AnchorTarget::Parent(), 10.0F).has_value());
    calculate();

    // 锚点几何在本帧已求解完毕，不应再留下下一帧的布局脏标记。
    EXPECT_TRUE(registry().view<components::LayoutDirtyTag>().empty());
}

TEST_F(AnchorsTest, SiblingChainSolvesInDependencyOrder)
{
    const auto root = makeRoot();
    const auto first = makeFixedChild(40.0F, 20.0F);
    const auto second = makeFixedChild(30.0F, 20.0F);
    const auto third = makeFixedChild(20.0F, 20.0F);

    // 反序挂载，验证求解顺序由约束图而非插入顺序决定。
    attach(root, third);
    attach(root, second);
    attach(root, first);

    ASSERT_TRUE(layout::SetAnchor(first, AnchorLine::Left, AnchorTarget::Parent(), 0.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(first, AnchorLine::Top, AnchorTarget::Parent(), 0.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Left, AnchorTarget::Sibling(first), AnchorLine::Right, 0.0F)
                    .has_value());
    ASSERT_TRUE(layout::SetAnchor(third, AnchorLine::Left, AnchorTarget::Sibling(second), AnchorLine::Right, 0.0F)
                    .has_value());
    calculate();

    EXPECT_FLOAT_EQ(registry().get<components::Position>(first).value.x(), 0.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(second).value.x(), 40.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(third).value.x(), 70.0F);
}

TEST_F(AnchorsTest, TargetResizePropagatesToDependentSibling)
{
    const auto root = makeRoot();
    const auto first = makeFixedChild(40.0F, 20.0F);
    const auto second = makeFixedChild(30.0F, 20.0F);
    attach(root, first);
    attach(root, second);

    ASSERT_TRUE(layout::SetAnchorFill(first).has_value());
    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Left, AnchorTarget::Sibling(first), AnchorLine::Right, 5.0F)
                    .has_value());
    calculate();
    EXPECT_FLOAT_EQ(registry().get<components::Position>(second).value.x(), 405.0F);

    registry().get<components::Size>(root).size = Vec2{600.0F, 300.0F};
    utils::MarkLayoutDirty(m_runtime, root);
    calculate();
    EXPECT_FLOAT_EQ(registry().get<components::Position>(second).value.x(), 605.0F);
}

TEST_F(AnchorsTest, DependencyIndexTracksSiblingAndParentTargets)
{
    const auto root = makeRoot();
    const auto first = makeFixedChild(40.0F, 20.0F);
    const auto second = makeFixedChild(30.0F, 20.0F);
    const auto third = makeFixedChild(20.0F, 20.0F);
    attach(root, first);
    attach(root, second);
    attach(root, third);

    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Left, AnchorTarget::Sibling(first), AnchorLine::Right, 0.0F)
                    .has_value());
    ASSERT_TRUE(layout::SetAnchor(third, AnchorLine::Left, AnchorTarget::Parent(), 4.0F).has_value());

    systems::AnchorDependencyIndex index;
    index.Rebuild(registry());

    const auto internalRoot = ui::detail::ToInternal(root);
    const auto internalFirst = ui::detail::ToInternal(first);
    const auto internalSecond = ui::detail::ToInternal(second);
    const auto internalThird = ui::detail::ToInternal(third);

    const auto* siblingDependents = index.DependentsOf(internalFirst);
    ASSERT_NE(siblingDependents, nullptr);
    EXPECT_NE(std::ranges::find(*siblingDependents, internalSecond), siblingDependents->end());

    const auto* parentDependents = index.DependentsOf(internalRoot);
    ASSERT_NE(parentDependents, nullptr);
    EXPECT_NE(std::ranges::find(*parentDependents, internalThird), parentDependents->end());

    const auto* rootAnchors = index.AnchorsOfRoot(internalRoot);
    ASSERT_NE(rootAnchors, nullptr);
    EXPECT_EQ(rootAnchors->size(), 2U);
    EXPECT_EQ(index.DependentsOf(internalThird), nullptr);
}

TEST_F(AnchorsTest, AutoSizedAnchorUsesMeasuredImplicitSize)
{
    const auto root = makeRoot();
    const auto panel = factory::CreateVBoxLayout("anchors_auto_panel");
    attach(root, panel);
    const auto inner = makeFixedChild(80.0F, 40.0F);
    attach(panel, inner);

    // panel 使用 AUTO 策略且未声明尺寸，应通过 Yoga 内容测量得到 80x40。
    ASSERT_TRUE(layout::SetAnchorCenterIn(panel).has_value());
    calculate();

    const auto& size = registry().get<components::Size>(panel);
    EXPECT_FLOAT_EQ(size.size.x(), 80.0F);
    EXPECT_FLOAT_EQ(size.size.y(), 40.0F);
    EXPECT_NEAR(registry().get<components::Position>(panel).value.x(), 160.0F, 0.01F);
    EXPECT_NEAR(registry().get<components::Position>(panel).value.y(), 130.0F, 0.01F);

    const auto& implicit = registry().get<components::ImplicitSize>(panel);
    EXPECT_TRUE(implicit.hasWidth);
    EXPECT_TRUE(implicit.hasHeight);
    EXPECT_FLOAT_EQ(implicit.value.x(), 80.0F);
    EXPECT_FLOAT_EQ(implicit.value.y(), 40.0F);
}

TEST_F(AnchorsTest, ImplicitSizeNotOverriddenByAnchorResultOnSecondLayout)
{
    const auto root = makeRoot();
    const auto panel = factory::CreateVBoxLayout("anchors_stable_panel");
    attach(root, panel);
    const auto inner = makeFixedChild(80.0F, 40.0F);
    attach(panel, inner);

    ASSERT_TRUE(layout::SetAnchorFill(panel, AnchorTarget::Parent(), 20.0F).has_value());
    calculate();
    EXPECT_FLOAT_EQ(registry().get<components::Size>(panel).size.x(), 360.0F);

    // 再切回中心锚定时必须回到内容隐式尺寸，而不是上一轮的 Fill 结果。
    ASSERT_TRUE(layout::SetAnchorCenterIn(panel).has_value());
    calculate();
    EXPECT_FLOAT_EQ(registry().get<components::Size>(panel).size.x(), 80.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(panel).size.y(), 40.0F);
}

TEST_F(AnchorsTest, ClearLineAndAllDoNotRestoreSizeSnapshot)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild(80.0F, 40.0F);
    attach(root, child);

    ASSERT_TRUE(layout::SetAnchorFill(child, AnchorTarget::Parent(), 10.0F).has_value());
    registry().get<components::Size>(child).size = Vec2{25.0F, 15.0F};
    ASSERT_TRUE(layout::ClearAnchor(child, AnchorLine::Left).has_value());
    ASSERT_TRUE(layout::ClearAllAnchors(child).has_value());

    EXPECT_FALSE(registry().all_of<components::Anchors>(child));
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 25.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 15.0F);
}

TEST_F(AnchorsTest, SupportsNegativeAndExplicitMarginOverrides)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild(20.0F, 20.0F);
    attach(root, child);

    AnchorSet anchors;
    anchors.set(AnchorLine::Left, AnchorTarget::Parent(), 1.0F);
    anchors.set(AnchorLine::Top, AnchorTarget::Parent(), 2.0F);
    anchors.leftMargin = -10.0F;
    anchors.topMargin = 7.0F;
    ASSERT_TRUE(layout::SetAnchors(child, anchors).has_value());
    calculate();

    EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.x(), -10.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(child).value.y(), 7.0F);
}

TEST_F(AnchorsTest, RejectsLongSiblingCycle)
{
    const auto root = makeRoot();
    const auto first = makeFixedChild();
    const auto second = makeFixedChild();
    const auto third = makeFixedChild();
    attach(root, first);
    attach(root, second);
    attach(root, third);

    ASSERT_TRUE(layout::SetAnchor(first, AnchorLine::Left, AnchorTarget::Sibling(second), AnchorLine::Right, 0.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Left, AnchorTarget::Sibling(third), AnchorLine::Right, 0.0F).has_value());
    EXPECT_FALSE(layout::SetAnchor(third, AnchorLine::Left, AnchorTarget::Sibling(first), AnchorLine::Right, 0.0F).has_value());
}

TEST_F(AnchorsTest, BaselineUsesExplicitOffsetAndNonTextDefaultsToZero)
{
    const auto root = makeRoot();
    const auto first = makeFixedChild(40.0F, 20.0F);
    const auto second = makeFixedChild(40.0F, 20.0F);
    attach(root, first);
    attach(root, second);

    AnchorSet firstAnchors;
    firstAnchors.baselineOffset = 12.0F;
    firstAnchors.set(AnchorLine::Top, AnchorTarget::Parent(), 30.0F);
    ASSERT_TRUE(layout::SetAnchors(first, firstAnchors).has_value());
    AnchorSet secondAnchors;
    secondAnchors.set(AnchorLine::Baseline, AnchorTarget::Sibling(first), AnchorLine::Baseline, 0.0F);
    ASSERT_TRUE(layout::SetAnchors(second, secondAnchors).has_value());
    calculate();

    EXPECT_FLOAT_EQ(registry().get<components::Position>(first).value.y(), 30.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(second).value.y(), 42.0F);
}

TEST_F(AnchorsTest, ClampsDoubleEdgeSizeToMaxSize)
{
    const auto root = makeRoot();
    const auto child = makeFixedChild();
    attach(root, child);
    auto& size = registry().get<components::Size>(child);
    size.minSize = Vec2{40.0F, 30.0F};
    size.maxSize = Vec2{260.0F, 200.0F};

    ASSERT_TRUE(layout::SetAnchorFill(child).has_value());
    calculate();

    // 双边约束派生 400x300，超过 maxSize 时统一裁剪到上限。
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.x(), 260.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Size>(child).size.y(), 200.0F);
}

TEST_F(AnchorsTest, ClampsDoubleEdgeSizeToMinSize)
{
    const auto root = makeRoot();
    const auto first = makeFixedChild(30.0F, 20.0F);
    const auto second = makeFixedChild(10.0F, 10.0F);
    attach(root, first);
    attach(root, second);
    registry().get<components::Size>(second).minSize = Vec2{150.0F, 0.0F};

    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Left, AnchorTarget::Sibling(first), AnchorLine::Left, 0.0F)
                    .has_value());
    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Right, AnchorTarget::Sibling(first), AnchorLine::Right, 0.0F)
                    .has_value());
    calculate();

    // 双边派生宽度仅 30，低于 minSize 时抬升到 150。
    EXPECT_FLOAT_EQ(registry().get<components::Size>(second).size.x(), 150.0F);
}

TEST_F(AnchorsTest, DestroyedSiblingTargetClearsBindingAndReportsDiagnostic)
{
    const auto root = makeRoot();
    const auto first = makeFixedChild(40.0F, 20.0F);
    const auto second = makeFixedChild(30.0F, 20.0F);
    attach(root, first);
    attach(root, second);

    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Left, AnchorTarget::Sibling(first), AnchorLine::Right, 0.0F)
                    .has_value());
    calculate();
    ASSERT_TRUE(registry().all_of<components::Anchors>(second));
    ASSERT_TRUE(static_cast<bool>(registry().get<components::Anchors>(second).value.get(AnchorLine::Left)));

    registry().destroy(ui::detail::ToInternal(first));
    calculate();

    const auto& anchors = registry().get<components::Anchors>(second);
    EXPECT_FALSE(static_cast<bool>(anchors.value.get(AnchorLine::Left)));
    EXPECT_EQ(anchors.lastDiagnostic, AnchorDiagnostic::TargetLost);
}

TEST_F(AnchorsTest, ReparentInvalidatesSiblingBindingWithDiagnostic)
{
    const auto root = makeRoot();
    const auto otherRoot = makeRoot(200.0F, 100.0F);
    const auto first = makeFixedChild(40.0F, 20.0F);
    const auto second = makeFixedChild(30.0F, 20.0F);
    attach(root, first);
    attach(root, second);
    ASSERT_TRUE(layout::SetAnchor(second, AnchorLine::Left, AnchorTarget::Sibling(first), AnchorLine::Right, 0.0F)
                    .has_value());

    hierarchy::AddChild(otherRoot, second);

    const auto& anchors = registry().get<components::Anchors>(second);
    EXPECT_FALSE(static_cast<bool>(anchors.value.get(AnchorLine::Left)));
    EXPECT_EQ(anchors.lastDiagnostic, AnchorDiagnostic::TargetLost);
    EXPECT_EQ(registry().get<components::Hierarchy>(second).parent, ui::detail::ToInternal(otherRoot));
}

// ============================================================================
// 拓扑排序算法专项测试（验证迭代求解正确性）
// ============================================================================

TEST_F(AnchorsTest, TopologicalSortHandlesComplexDependencyGraph)
{
    // 验证复杂依赖图：root -> A -> B -> C -> D (链) + A -> E (分支)
    const auto root = makeRoot();
    const auto nodeA = makeFixedChild(40.0F, 20.0F);
    const auto nodeB = makeFixedChild(30.0F, 20.0F);
    const auto nodeC = makeFixedChild(25.0F, 20.0F);
    const auto nodeD = makeFixedChild(20.0F, 20.0F);
    const auto nodeE = makeFixedChild(35.0F, 20.0F);

    attach(root, nodeD);  // 反序挂载，验证拓扑排序不依赖插入顺序
    attach(root, nodeC);
    attach(root, nodeE);
    attach(root, nodeB);
    attach(root, nodeA);

    ASSERT_TRUE(layout::SetAnchor(nodeA, AnchorLine::Left, AnchorTarget::Parent(), 10.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(nodeB, AnchorLine::Left, AnchorTarget::Sibling(nodeA), AnchorLine::Right, 5.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(nodeC, AnchorLine::Left, AnchorTarget::Sibling(nodeB), AnchorLine::Right, 3.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(nodeD, AnchorLine::Left, AnchorTarget::Sibling(nodeC), AnchorLine::Right, 2.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(nodeE, AnchorLine::Left, AnchorTarget::Sibling(nodeA), AnchorLine::Right, 0.0F).has_value());

    calculate();

    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeA).value.x(), 10.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeB).value.x(), 55.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeC).value.x(), 88.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeD).value.x(), 115.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeE).value.x(), 50.0F);
}

TEST_F(AnchorsTest, TopologicalSortHandlesDiamondDependency)
{
    // 菱形依赖：A -> B/C -> D
    const auto root = makeRoot();
    const auto nodeA = makeFixedChild(40.0F, 20.0F);
    const auto nodeB = makeFixedChild(30.0F, 20.0F);
    const auto nodeC = makeFixedChild(30.0F, 20.0F);
    const auto nodeD = makeFixedChild(20.0F, 20.0F);

    attach(root, nodeD);
    attach(root, nodeC);
    attach(root, nodeB);
    attach(root, nodeA);

    ASSERT_TRUE(layout::SetAnchor(nodeA, AnchorLine::Top, AnchorTarget::Parent(), 0.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(nodeB, AnchorLine::Top, AnchorTarget::Sibling(nodeA), AnchorLine::Bottom, 5.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(nodeC, AnchorLine::Top, AnchorTarget::Sibling(nodeA), AnchorLine::Bottom, 10.0F).has_value());
    ASSERT_TRUE(layout::SetAnchor(nodeD, AnchorLine::Top, AnchorTarget::Sibling(nodeB), AnchorLine::Bottom, 3.0F).has_value());

    calculate();

    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeA).value.y(), 0.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeB).value.y(), 25.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeC).value.y(), 30.0F);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(nodeD).value.y(), 48.0F);
}

TEST_F(AnchorsTest, LargeDepthChainDoesNotOverflow)
{
    // 验证50层深度链不会栈溢出（拓扑排序是迭代非递归）
    const auto root = makeRoot(2000.0F, 300.0F);
    constexpr int CHAIN_LENGTH = 50;
    constexpr float CHILD_WIDTH = 30.0F;
    constexpr float CHILD_HEIGHT = 20.0F;
    constexpr float GAP = 2.0F;
    std::vector<ui::entity> chain;

    for (int i = 0; i < CHAIN_LENGTH; ++i)
    {
        chain.push_back(makeFixedChild(CHILD_WIDTH, CHILD_HEIGHT));
        attach(root, chain.back());
    }

    ASSERT_TRUE(layout::SetAnchor(chain[0], AnchorLine::Left, AnchorTarget::Parent(), 0.0F).has_value());
    for (int i = 1; i < CHAIN_LENGTH; ++i)
    {
        ASSERT_TRUE(layout::SetAnchor(chain[i], AnchorLine::Left, AnchorTarget::Sibling(chain[i - 1]),
                          AnchorLine::Right, GAP)
                .has_value());
    }

    EXPECT_NO_THROW(calculate());

    // 首节点 x = 0；末节点之前只有 CHAIN_LENGTH - 1 个宽度和间距。
    constexpr float EXPECTED_X = static_cast<float>(CHAIN_LENGTH - 1) * (CHILD_WIDTH + GAP);
    EXPECT_FLOAT_EQ(registry().get<components::Position>(chain.back()).value.x(), EXPECTED_X);
}

}  // namespace
}  // namespace ui::tests