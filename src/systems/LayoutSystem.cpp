#include "LayoutSystem.hpp"

#include "core/UiRuntime.hpp"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <unordered_set>
#include <utility>
#include <vector>

#include "helper/Helper.hpp"

#include "common/Events.hpp"
#include "common/GlobalContext.hpp"
#include "ui/Policies.hpp"
#include "common/Tags.hpp"
#include "entt/entity/fwd.hpp"
#include "common/components/Layout.hpp"
#include "common/Table.hpp"
#include "common/components/Interaction.hpp"
#include "common/Types.hpp"
#include "entt/entity/entity.hpp"
#include "common/components/Data.hpp"
#include "utils/Registry.hpp"
#include <memory>
#include <unordered_map>
#include "yoga/YGConfig.h"
#include "yoga/YGNode.h"
#include "traits/PoliciesTraits.hpp"
#include "yoga/YGEnums.h"
#include "yoga/YGValue.h"
#include "yoga/YGNodeStyle.h"
#include "yoga/YGNodeLayout.h"

namespace ui::systems
{
namespace
{

constexpr int MAX_HIERARCHY_DEPTH = 1000;
constexpr float SCROLLBAR_GUTTER = 14.0F;
constexpr float DEFAULT_LEAF_WIDTH = 100.0F;
constexpr float DEFAULT_LEAF_HEIGHT = 20.0F;

[[nodiscard]] std::uint16_t GetSizeAxisPolicy(policies::Size policy, bool horizontal)
{
    const auto value = static_cast<std::uint16_t>(policy);
    return value & (horizontal ? 0x000FU : 0x0F00U);
}

[[nodiscard]] bool IsSizePolicyExpanding(std::uint16_t policy, bool horizontal)
{
    return policy == (horizontal ? static_cast<std::uint16_t>(policies::Size::H_FILL)
                                 : static_cast<std::uint16_t>(policies::Size::V_FILL)) ||
           policy == (horizontal ? static_cast<std::uint16_t>(policies::Size::H_EXPANDING)
                                 : static_cast<std::uint16_t>(policies::Size::V_EXPANDING)) ||
           policy == (horizontal ? static_cast<std::uint16_t>(policies::Size::H_MINIMUM_EXPANDING)
                                 : static_cast<std::uint16_t>(policies::Size::V_MINIMUM_EXPANDING));
}

[[nodiscard]] bool IsSizePolicyAuto(std::uint16_t policy, bool horizontal)
{
    return policy == (horizontal ? static_cast<std::uint16_t>(policies::Size::H_AUTO)
                                 : static_cast<std::uint16_t>(policies::Size::V_AUTO)) ||
           policy == (horizontal ? static_cast<std::uint16_t>(policies::Size::H_MINIMUM)
                                 : static_cast<std::uint16_t>(policies::Size::V_MINIMUM)) ||
           IsSizePolicyExpanding(policy, horizontal) ||
           policy == (horizontal ? static_cast<std::uint16_t>(policies::Size::H_MAXIMUM)
                                 : static_cast<std::uint16_t>(policies::Size::V_MAXIMUM)) ||
           policy == (horizontal ? static_cast<std::uint16_t>(policies::Size::H_IGNORED)
                                 : static_cast<std::uint16_t>(policies::Size::V_IGNORED));
}

[[nodiscard]] bool IsLayoutParticipant(Registry& reg, entt::entity entity)
{
    if (reg.any_of<components::TableCellWidgetTag>(entity))
    {
        return false;
    }
    return reg.any_of<components::SpacerTag>(entity) || reg.all_of<components::Position, components::Size>(entity);
}

void DetachFromOwnerIfNeeded(YGNodeRef ownerNode, YGNodeRef childNode, YGNodeRef targetNode)
{
    if (ownerNode != nullptr && ownerNode != targetNode)
    {
        YGNodeRemoveChild(ownerNode, childNode);
    }
}

[[nodiscard]] policies::Alignment ResolveContainerAlignment(Registry& reg, entt::entity entity,
                                                            const components::LayoutInfo& layoutInfo)
{
    const auto* scrollArea = reg.try_get<components::ScrollArea>(entity);
    if (scrollArea == nullptr)
    {
        return layoutInfo.alignment;
    }

    policies::Alignment alignment = layoutInfo.alignment;

    auto hasHorizontalAlignment = [&](policies::Alignment value)
    {
        return policies::HasFlag(value, policies::Alignment::LEFT) ||
               policies::HasFlag(value, policies::Alignment::HCENTER) ||
               policies::HasFlag(value, policies::Alignment::RIGHT);
    };

    auto hasVerticalAlignment = [&](policies::Alignment value)
    {
        return policies::HasFlag(value, policies::Alignment::TOP) ||
               policies::HasFlag(value, policies::Alignment::VCENTER) ||
               policies::HasFlag(value, policies::Alignment::BOTTOM);
    };

    if (!hasHorizontalAlignment(alignment))
    {
        alignment = alignment | policies::Alignment::HCENTER;
    }

    if (!hasVerticalAlignment(alignment))
    {
        alignment = alignment | policies::Alignment::VCENTER;
    }

    switch (scrollArea->scroll)
    {
        case policies::Scroll::VERTICAL:
            alignment = static_cast<policies::Alignment>((static_cast<uint8_t>(alignment) &
                                                          ~static_cast<uint8_t>(policies::Alignment::BOTTOM) &
                                                          ~static_cast<uint8_t>(policies::Alignment::VCENTER)) |
                                                         static_cast<uint8_t>(policies::Alignment::TOP));
            break;
        case policies::Scroll::HORIZONTAL:
            alignment = static_cast<policies::Alignment>((static_cast<uint8_t>(alignment) &
                                                          ~static_cast<uint8_t>(policies::Alignment::RIGHT) &
                                                          ~static_cast<uint8_t>(policies::Alignment::HCENTER)) |
                                                         static_cast<uint8_t>(policies::Alignment::LEFT));
            break;
        case policies::Scroll::BOTH:
            alignment = policies::Alignment::TOP_LEFT;
            break;
        case policies::Scroll::NO_SCROLL:
        default:
            break;
    }

    return alignment;
}

[[nodiscard]] Vec4 ResolveEffectivePadding(Registry& reg, entt::entity entity)
{
    Vec4 paddingValues{0.0F, 0.0F, 0.0F, 0.0F};
    if (const auto* padding = reg.try_get<components::Padding>(entity))
    {
        paddingValues = padding->values;
    }

    const auto* scrollArea = reg.try_get<components::ScrollArea>(entity);
    if (scrollArea == nullptr || policies::HasFlag(scrollArea->scrollBar, policies::ScrollBar::NO_VISIBILITY))
    {
        return paddingValues;
    }

    if (scrollArea->scroll == policies::Scroll::VERTICAL || scrollArea->scroll == policies::Scroll::BOTH)
    {
        paddingValues.y() += SCROLLBAR_GUTTER;
    }

    if (scrollArea->scroll == policies::Scroll::HORIZONTAL || scrollArea->scroll == policies::Scroll::BOTH)
    {
        paddingValues.z() += SCROLLBAR_GUTTER;
    }

    return paddingValues;
}

void SetPaddingIfChanged(YGNodeRef node, YGEdge edge, float value)
{
    const YGValue current = YGNodeStyleGetPadding(node, edge);
    if (current.unit != YGUnitPoint || current.value != value)
    {
        YGNodeStyleSetPadding(node, edge, value);
    }
}

void ConfigureLayoutDirectionAndGap(Registry& reg, entt::entity entity, YGNodeRef node)
{
    const auto* layoutInfo = reg.try_get<components::LayoutInfo>(entity);
    if (layoutInfo == nullptr)
    {
        return;
    }

    const YGFlexDirection targetDirection =
        (layoutInfo->direction == policies::LayoutDirection::VERTICAL) ? YGFlexDirectionColumn : YGFlexDirectionRow;
    if (YGNodeStyleGetFlexDirection(node) != targetDirection)
    {
        YGNodeStyleSetFlexDirection(node, targetDirection);
    }

    const YGValue currentGap = YGNodeStyleGetGap(node, YGGutterAll);
    if (currentGap.unit != YGUnitPoint || currentGap.value != layoutInfo->spacing)
    {
        YGNodeStyleSetGap(node, YGGutterAll, layoutInfo->spacing);
    }
}

void ConfigurePadding(Registry& reg, entt::entity entity, YGNodeRef node)
{
    const Vec4 effectivePadding = ResolveEffectivePadding(reg, entity);
    SetPaddingIfChanged(node, YGEdgeTop, effectivePadding.x());
    SetPaddingIfChanged(node, YGEdgeRight, effectivePadding.y());
    SetPaddingIfChanged(node, YGEdgeBottom, effectivePadding.z());
    SetPaddingIfChanged(node, YGEdgeLeft, effectivePadding.w());
}

[[nodiscard]] bool ConfigureSpacerNode(Registry& reg, entt::entity entity, YGNodeRef node)
{
    if (!reg.any_of<components::SpacerTag>(entity))
    {
        return false;
    }

    const auto* spacer = reg.try_get<components::Spacer>(entity);
    const float stretchFactor = spacer != nullptr ? static_cast<float>(spacer->stretchFactor) : 1.0F;

    if (YGNodeStyleGetFlexGrow(node) != stretchFactor)
    {
        YGNodeStyleSetFlexGrow(node, stretchFactor);
    }

    if (YGNodeStyleGetFlexShrink(node) != 1.0F)
    {
        YGNodeStyleSetFlexShrink(node, 1.0F);
    }

    const YGValue basis = YGNodeStyleGetFlexBasis(node);
    if (basis.unit != YGUnitPoint || basis.value != 0.0F)
    {
        YGNodeStyleSetFlexBasis(node, 0.0F);
    }

    const YGValue minWidth = YGNodeStyleGetMinWidth(node);
    if (minWidth.unit != YGUnitPoint || minWidth.value != 0.0F)
    {
        YGNodeStyleSetMinWidth(node, 0.0F);
    }

    const YGValue minHeight = YGNodeStyleGetMinHeight(node);
    if (minHeight.unit != YGUnitPoint || minHeight.value != 0.0F)
    {
        YGNodeStyleSetMinHeight(node, 0.0F);
    }

    return true;
}

void ConfigureMainAxisFlex(const components::Size& sizeComp, YGNodeRef node, bool isRow, bool parentIsScrollArea)
{
    const std::uint16_t axisPolicy = GetSizeAxisPolicy(sizeComp.sizePolicy, isRow);
    const bool fixed = axisPolicy == (isRow ? static_cast<std::uint16_t>(policies::Size::H_FIXED)
                                            : static_cast<std::uint16_t>(policies::Size::V_FIXED));
    const bool minimum = axisPolicy == (isRow ? static_cast<std::uint16_t>(policies::Size::H_MINIMUM)
                                              : static_cast<std::uint16_t>(policies::Size::V_MINIMUM));
    const bool maximum = axisPolicy == (isRow ? static_cast<std::uint16_t>(policies::Size::H_MAXIMUM)
                                              : static_cast<std::uint16_t>(policies::Size::V_MAXIMUM));
    const bool expanding = IsSizePolicyExpanding(axisPolicy, isRow);
    const bool ignored = axisPolicy == (isRow ? static_cast<std::uint16_t>(policies::Size::H_IGNORED)
                                              : static_cast<std::uint16_t>(policies::Size::V_IGNORED));
    const bool preferred = IsSizePolicyAuto(axisPolicy, isRow);

    if (expanding || ignored || preferred || minimum || maximum)
    {
        // Qt Preferred/Minimum/Maximum 使用首选尺寸参与布局，但不会像
        // Expanding/MinimumExpanding 一样主动争抢额外空间。
        const float grow = (expanding || ignored) ? 1.0F : 0.0F;
        const float shrink = (fixed || minimum) ? 0.0F : 1.0F;
        if (YGNodeStyleGetFlexGrow(node) != grow)
        {
            YGNodeStyleSetFlexGrow(node, grow);
        }
        if (YGNodeStyleGetFlexShrink(node) != shrink)
        {
            YGNodeStyleSetFlexShrink(node, shrink);
        }

        const YGValue basis = YGNodeStyleGetFlexBasis(node);
        const bool zeroBasis = expanding || ignored;
        if (zeroBasis && (basis.unit != YGUnitPoint || basis.value != 0.0F))
        {
            YGNodeStyleSetFlexBasis(node, 0.0F);
        }
        return;
    }

    if (YGNodeStyleGetFlexGrow(node) != 0.0F)
    {
        YGNodeStyleSetFlexGrow(node, 0.0F);
    }

    const float shrinkValue = (fixed || parentIsScrollArea) ? 0.0F : 1.0F;
    if (YGNodeStyleGetFlexShrink(node) != shrinkValue)
    {
        YGNodeStyleSetFlexShrink(node, shrinkValue);
    }
}

void ConfigureCrossAxisStretch(const components::Size& sizeComp, YGNodeRef node, bool isRow)
{
    const std::uint16_t crossAxisPolicy = GetSizeAxisPolicy(sizeComp.sizePolicy, !isRow);
    const bool crossAxisFill = IsSizePolicyExpanding(crossAxisPolicy, !isRow);
    if (crossAxisFill && YGNodeStyleGetAlignSelf(node) != YGAlignStretch)
    {
        YGNodeStyleSetAlignSelf(node, YGAlignStretch);
    }
}

void ConfigureFlexBehaviorFromSize(const components::Size& sizeComp, YGNodeRef node, bool isRow,
                                   bool parentIsScrollArea)
{
    ConfigureMainAxisFlex(sizeComp, node, isRow, parentIsScrollArea);
    ConfigureCrossAxisStretch(sizeComp, node, isRow);
}

void ConfigureExplicitWidth(const components::Size& sizeComp, YGNodeRef node, bool declaredOnly)
{
    const float declaredWidth = sizeComp.hasDeclaredWidth ? sizeComp.declaredSize.x() : sizeComp.size.x();
    const bool widthFixed = GetSizeAxisPolicy(sizeComp.sizePolicy, true) ==
                            static_cast<std::uint16_t>(policies::Size::H_FIXED);
    const bool widthAuto = IsSizePolicyAuto(GetSizeAxisPolicy(sizeComp.sizePolicy, true), true);
    const bool widthPercent = GetSizeAxisPolicy(sizeComp.sizePolicy, true) ==
                              static_cast<std::uint16_t>(policies::Size::H_PERCENTAGE);

    const YGValue currentWidth = YGNodeStyleGetWidth(node);
    if (widthFixed && (sizeComp.hasDeclaredWidth || (!declaredOnly && declaredWidth > 0.0F)))
    {
        if (currentWidth.unit != YGUnitPoint || currentWidth.value != declaredWidth)
        {
            YGNodeStyleSetWidth(node, declaredWidth);
        }
        return;
    }

    if (widthPercent)
    {
        const float percentValue = sizeComp.percentage * 100.0F;
        if (currentWidth.unit != YGUnitPercent || currentWidth.value != percentValue)
        {
            YGNodeStyleSetWidthPercent(node, percentValue);
        }
        return;
    }

    if (widthAuto && currentWidth.unit != YGUnitAuto)
    {
        YGNodeStyleSetWidthAuto(node);
    }
}

void ConfigureExplicitHeight(const components::Size& sizeComp, YGNodeRef node, bool declaredOnly)
{
    const float declaredHeight = sizeComp.hasDeclaredHeight ? sizeComp.declaredSize.y() : sizeComp.size.y();
    const bool heightFixed = GetSizeAxisPolicy(sizeComp.sizePolicy, false) ==
                             static_cast<std::uint16_t>(policies::Size::V_FIXED);
    const bool heightAuto = IsSizePolicyAuto(GetSizeAxisPolicy(sizeComp.sizePolicy, false), false);
    const bool heightPercent = GetSizeAxisPolicy(sizeComp.sizePolicy, false) ==
                               static_cast<std::uint16_t>(policies::Size::V_PERCENTAGE);

    const YGValue currentHeight = YGNodeStyleGetHeight(node);
    if (heightFixed && (sizeComp.hasDeclaredHeight || declaredHeight > 0.0F))
    {
        if (currentHeight.unit != YGUnitPoint || currentHeight.value != declaredHeight)
        {
            YGNodeStyleSetHeight(node, declaredHeight);
        }
        return;
    }

    if (heightPercent)
    {
        const float percentValue = sizeComp.percentage * 100.0F;
        if (currentHeight.unit != YGUnitPercent || currentHeight.value != percentValue)
        {
            YGNodeStyleSetHeightPercent(node, percentValue);
        }
        return;
    }

    if (!heightAuto)
    {
        return;
    }

    if (sizeComp.hasDeclaredHeight || (!declaredOnly && declaredHeight > 0.0F))
    {
        if (currentHeight.unit != YGUnitPoint || currentHeight.value != declaredHeight)
        {
            YGNodeStyleSetHeight(node, declaredHeight);
        }
        return;
    }

    if (currentHeight.unit != YGUnitAuto)
    {
        YGNodeStyleSetHeightAuto(node);
    }
}

void ConfigureExplicitSize(const components::Size& sizeComp, YGNodeRef node, bool declaredOnly)
{
    ConfigureExplicitWidth(sizeComp, node, declaredOnly);
    ConfigureExplicitHeight(sizeComp, node, declaredOnly);
}

void ConfigureMinMaxSize(const components::Size& sizeComp, YGNodeRef node)
{
    auto setMinOrMax = [node](auto getter, auto setter, float value, bool isMax)
    {
        const YGValue current = getter(node);
        if (isMax)
        {
            if (value < FLT_MAX && (current.unit != YGUnitPoint || current.value != value))
            {
                setter(node, value);
            }
            return;
        }

        if (value > 0.0F && (current.unit != YGUnitPoint || current.value != value))
        {
            setter(node, value);
        }
    };

    setMinOrMax(YGNodeStyleGetMinWidth, YGNodeStyleSetMinWidth, sizeComp.minSize.x(), false);
    setMinOrMax(YGNodeStyleGetMinHeight, YGNodeStyleSetMinHeight, sizeComp.minSize.y(), false);
    setMinOrMax(YGNodeStyleGetMaxWidth, YGNodeStyleSetMaxWidth, sizeComp.maxSize.x(), true);
    setMinOrMax(YGNodeStyleGetMaxHeight, YGNodeStyleSetMaxHeight, sizeComp.maxSize.y(), true);
}

void ConfigureSizeNode(Registry& reg, entt::entity entity, YGNodeRef node)
{
    auto* sizeComp = reg.try_get<components::Size>(entity);
    if (sizeComp == nullptr)
    {
        return;
    }

    policies::LayoutDirection parentDirection = policies::LayoutDirection::VERTICAL;
    bool parentIsScrollArea = false;
    if (const auto* hierarchy = reg.try_get<components::Hierarchy>(entity))
    {
        if (hierarchy->parent != entt::null)
        {
            if (const auto* parentLayout = reg.try_get<components::LayoutInfo>(hierarchy->parent))
            {
                parentDirection = parentLayout->direction;
            }
            parentIsScrollArea = reg.any_of<components::ScrollArea>(hierarchy->parent);
        }
    }

    const bool isRow = (parentDirection == policies::LayoutDirection::HORIZONTAL);
    ConfigureFlexBehaviorFromSize(*sizeComp, node, isRow, parentIsScrollArea);
    // Anchor 节点的尺寸由求解器拥有；未声明的轴必须保持 auto，否则上一轮 computed size
    // 会被写回 Yoga 样式，导致内容隐式尺寸测量永远得到上一帧的锚点结果。
    const bool declaredOnly = reg.any_of<components::Anchors>(entity);
    ConfigureExplicitSize(*sizeComp, node, declaredOnly);
    ConfigureMinMaxSize(*sizeComp, node);
}

void ConfigureAbsolutePosition(Registry& reg, entt::entity entity, YGNodeRef node)
{
    // Yoga 节点会复用，必须清除前次锚点/绝对定位样式。
    YGNodeStyleSetPositionType(node, YGPositionTypeRelative);
    for (const auto edge : {YGEdgeLeft, YGEdgeRight, YGEdgeTop, YGEdgeBottom})
    {
        YGNodeStyleSetPosition(node, edge, YGUndefined);
    }
    const auto* margin = reg.try_get<components::Margin>(entity);
    YGNodeStyleSetMargin(node, YGEdgeLeft, margin != nullptr ? margin->values.w() : 0.0F);
    YGNodeStyleSetMargin(node, YGEdgeTop, margin != nullptr ? margin->values.x() : 0.0F);
    if (reg.any_of<components::Anchors>(entity))
    {
        YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);
        return;
    }
    auto* positionComp = reg.try_get<components::Position>(entity);
    if (positionComp == nullptr)
    {
        return;
    }

    const bool horizontalAbsolute = policies::HasFlag(positionComp->positionPolicy, policies::Position::H_ABSOLUTE);
    const bool verticalAbsolute = policies::HasFlag(positionComp->positionPolicy, policies::Position::V_ABSOLUTE);
    if (!horizontalAbsolute && !verticalAbsolute)
    {
        return;
    }

    if (YGNodeStyleGetPositionType(node) != YGPositionTypeAbsolute)
    {
        YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);
    }

    if (horizontalAbsolute)
    {
        const YGValue currentLeft = YGNodeStyleGetPosition(node, YGEdgeLeft);
        if (currentLeft.unit != YGUnitPoint || currentLeft.value != positionComp->value.x())
        {
            YGNodeStyleSetPosition(node, YGEdgeLeft, positionComp->value.x());
        }
    }

    if (verticalAbsolute)
    {
        const YGValue currentTop = YGNodeStyleGetPosition(node, YGEdgeTop);
        if (currentTop.unit != YGUnitPoint || currentTop.value != positionComp->value.y())
        {
            YGNodeStyleSetPosition(node, YGEdgeTop, positionComp->value.y());
        }
    }
}

[[nodiscard]] YGJustify ResolveJustifyContent(policies::Alignment alignment, bool isRow)
{
    auto has = [&](policies::Alignment flag) { return policies::HasFlag(alignment, flag); };

    if (isRow)
    {
        if (has(policies::Alignment::HCENTER))
        {
            return YGJustifyCenter;
        }
        if (has(policies::Alignment::RIGHT))
        {
            return YGJustifyFlexEnd;
        }
        if (has(policies::Alignment::LEFT))
        {
            return YGJustifyFlexStart;
        }
        return YGJustifyCenter;
    }

    if (has(policies::Alignment::VCENTER))
    {
        return YGJustifyCenter;
    }
    if (has(policies::Alignment::BOTTOM))
    {
        return YGJustifyFlexEnd;
    }
    if (has(policies::Alignment::TOP))
    {
        return YGJustifyFlexStart;
    }
    return YGJustifyCenter;
}

[[nodiscard]] YGAlign ResolveAlignItems(policies::Alignment alignment, bool isRow)
{
    auto has = [&](policies::Alignment flag) { return policies::HasFlag(alignment, flag); };

    if (isRow)
    {
        if (has(policies::Alignment::VCENTER))
        {
            return YGAlignCenter;
        }
        if (has(policies::Alignment::BOTTOM))
        {
            return YGAlignFlexEnd;
        }
        if (has(policies::Alignment::TOP))
        {
            return YGAlignFlexStart;
        }
        return YGAlignCenter;
    }

    if (has(policies::Alignment::HCENTER))
    {
        return YGAlignCenter;
    }
    if (has(policies::Alignment::RIGHT))
    {
        return YGAlignFlexEnd;
    }
    if (has(policies::Alignment::LEFT))
    {
        return YGAlignFlexStart;
    }
    return YGAlignCenter;
}

void ConfigureOverflow(Registry& reg, entt::entity entity, YGNodeRef node)
{
    const YGOverflow targetOverflow = reg.any_of<components::ScrollArea>(entity) ? YGOverflowScroll : YGOverflowHidden;
    if (YGNodeStyleGetOverflow(node) != targetOverflow)
    {
        YGNodeStyleSetOverflow(node, targetOverflow);
    }
}

void ConfigureContainerAlignmentAndOverflow(Registry& reg, entt::entity entity, YGNodeRef node)
{
    const auto* layoutInfo = reg.try_get<components::LayoutInfo>(entity);
    if (layoutInfo == nullptr)
    {
        return;
    }

    const bool isRow = (layoutInfo->direction == policies::LayoutDirection::HORIZONTAL);
    const policies::Alignment alignment = ResolveContainerAlignment(reg, entity, *layoutInfo);
    const YGJustify justify = ResolveJustifyContent(alignment, isRow);
    const YGAlign alignItems = ResolveAlignItems(alignment, isRow);

    if (YGNodeStyleGetJustifyContent(node) != justify)
    {
        YGNodeStyleSetJustifyContent(node, justify);
    }

    if (YGNodeStyleGetAlignItems(node) != alignItems)
    {
        YGNodeStyleSetAlignItems(node, alignItems);
    }

    ConfigureOverflow(reg, entity, node);
}

void ConfigureLeafAutoSize(Registry& reg, entt::entity entity, YGNodeRef node)
{
    // 绝对锚点的尺寸由边缘约束、显式 Size 或 Yoga 的已有测量结果决定；
    // 这里的默认最小尺寸不能覆盖 Fill/Center 的锚点语义。
    if (reg.any_of<components::LayoutInfo, components::Anchors>(entity))
    {
        return;
    }

    const auto* sizeComp = reg.try_get<components::Size>(entity);
    if (sizeComp == nullptr)
    {
        return;
    }

    float defaultWidth = DEFAULT_LEAF_WIDTH;
    const float defaultHeight = DEFAULT_LEAF_HEIGHT;

    if (const auto* text = reg.try_get<components::Text>(entity))
    {
        if (!text->content.empty())
        {
            defaultWidth = (static_cast<float>(text->content.length()) * 8.0F) + 10.0F;
        }
    }

    if (IsSizePolicyAuto(GetSizeAxisPolicy(sizeComp->sizePolicy, true), true))
    {
        const YGValue currentMinWidth = YGNodeStyleGetMinWidth(node);
        if (currentMinWidth.unit != YGUnitPoint || currentMinWidth.value != defaultWidth)
        {
            YGNodeStyleSetMinWidth(node, defaultWidth);
        }
    }

    if (IsSizePolicyAuto(GetSizeAxisPolicy(sizeComp->sizePolicy, false), false))
    {
        const YGValue currentMinHeight = YGNodeStyleGetMinHeight(node);
        if (currentMinHeight.unit != YGUnitPoint || currentMinHeight.value != defaultHeight)
        {
            YGNodeStyleSetMinHeight(node, defaultHeight);
        }
    }
}

[[nodiscard]] float NormalizeLayoutValue(float value)
{
    return std::isnan(value) ? 0.0F : value;
}

void UpdateTableCellEntityLayouts(Registry& reg, entt::entity tableEntity, YGNodeRef tableNode)
{
    const auto* info = reg.try_get<components::TableInfo>(tableEntity);
    if (info == nullptr || info->columnCount <= 0)
    {
        return;
    }

    float totalWidth = NormalizeLayoutValue(YGNodeLayoutGetWidth(tableNode));
    if (const auto* sizeComp = reg.try_get<components::Size>(tableEntity))
    {
        totalWidth = sizeComp->size.x();
    }

    const std::vector<float> colWidths = ui::table::ComputeColumnWidths(*info, totalWidth);
    const float effectiveRowHeight = std::max(0.0F, std::max(info->rowHeight, info->minRowHeight));
    const int rowCount = static_cast<int>(info->cells.size());
    for (int row = 0; row < rowCount; ++row)
    {
        const float cellY = info->headerHeight + (static_cast<float>(row) * effectiveRowHeight);
        float cellX = 0.0F;
        for (int col = 0; col < info->columnCount; ++col)
        {
            const float colWidth = colWidths.at(static_cast<size_t>(col));
            const auto& cells = info->cells.at(static_cast<size_t>(row));
            if (static_cast<size_t>(col) >= cells.size())
            {
                continue;
            }
            const auto& cell = cells.at(static_cast<size_t>(col));
            if (cell.cellEntity != entt::null && reg.valid(cell.cellEntity))
            {
                bool geometryChanged = false;
                if (auto* pos = reg.try_get<components::Position>(cell.cellEntity))
                {
                    geometryChanged = geometryChanged || pos->value.x() != cellX || pos->value.y() != cellY;
                    pos->value.x() = cellX;
                    pos->value.y() = cellY;
                }
                if (auto* sizeComp = reg.try_get<components::Size>(cell.cellEntity))
                {
                    geometryChanged = geometryChanged || sizeComp->size.x() != colWidth ||
                                      sizeComp->size.y() != effectiveRowHeight;
                    sizeComp->size.x() = colWidth;
                    sizeComp->size.y() = effectiveRowHeight;
                }
                if (geometryChanged)
                {
                    ui::utils::MarkVisualChanged(reg.runtime(), ui::detail::ToPublic(cell.cellEntity));
                }
            }
            cellX += colWidth;
        }
    }
}

void UpdateEntityLayoutFromYoga(Registry& reg, entt::entity entity, YGNodeRef node)
{
    bool isDirty = false;

    const float left = NormalizeLayoutValue(YGNodeLayoutGetLeft(node));
    const float top = NormalizeLayoutValue(YGNodeLayoutGetTop(node));
    const float width = YGNodeLayoutGetWidth(node);
    const float height = YGNodeLayoutGetHeight(node);

    if (auto* positionComp = reg.try_get<components::Position>(entity); positionComp != nullptr)
    {
        if (positionComp->value.x() != left || positionComp->value.y() != top)
        {
            positionComp->value.x() = left;
            positionComp->value.y() = top;
            isDirty = true;
        }
    }

    if (auto* sizeComp = reg.try_get<components::Size>(entity); sizeComp != nullptr)
    {
        // FIXED 节点的 size 由用户显式指定，不应被 Yoga 溢出计算结果覆盖；
        // Yoga 已用该精确值约束了子节点布局，position 回写不受影响。
        const bool isFixed = GetSizeAxisPolicy(sizeComp->sizePolicy, true) ==
                                 static_cast<std::uint16_t>(policies::Size::H_FIXED) &&
                             GetSizeAxisPolicy(sizeComp->sizePolicy, false) ==
                                 static_cast<std::uint16_t>(policies::Size::V_FIXED);
        if (!isFixed || reg.any_of<components::Anchors>(entity))
        {
            const bool widthChanged = (!std::isnan(width) && width > 0.0F && sizeComp->size.x() != width);
            const bool heightChanged = (!std::isnan(height) && height > 0.0F && sizeComp->size.y() != height);

            if (widthChanged || heightChanged)
            {
                if (widthChanged)
                {
                    sizeComp->size.x() = width;
                }
                if (heightChanged)
                {
                    sizeComp->size.y() = height;
                }
                isDirty = true;
            }
        }
    }

    if (isDirty)
    {
        utils::MarkRenderDirty(reg.runtime(), detail::ToPublic(entity));
    }
}

void UpdateScrollAreaContentSize(Registry& reg, entt::entity entity, YGNodeRef node)
{
    auto* scrollArea = reg.try_get<components::ScrollArea>(entity);
    if (scrollArea == nullptr || reg.any_of<components::TextEditTag>(entity))
    {
        return;
    }

    const auto* hierarchy = reg.try_get<components::Hierarchy>(entity);
    if (hierarchy == nullptr)
    {
        return;
    }

    const std::uint32_t childCount = YGNodeGetChildCount(node);
    if (childCount == 0U)
    {
        return;
    }

    std::uint32_t yogaChildIndex = 0U;
    float maxContentRight = 0.0F;
    float maxContentBottom = 0.0F;

    for (entt::entity const child : hierarchy->children)
    {
        if (!IsLayoutParticipant(reg, child))
        {
            continue;
        }

        if (yogaChildIndex >= childCount)
        {
            break;
        }

        YGNodeRef childNode = YGNodeGetChild(node, yogaChildIndex);
        const float childLeft = NormalizeLayoutValue(YGNodeLayoutGetLeft(childNode));
        const float childTop = NormalizeLayoutValue(YGNodeLayoutGetTop(childNode));
        const float childWidth = NormalizeLayoutValue(YGNodeLayoutGetWidth(childNode));
        const float childHeight = NormalizeLayoutValue(YGNodeLayoutGetHeight(childNode));

        maxContentRight = std::max(maxContentRight, childLeft + childWidth);
        maxContentBottom = std::max(maxContentBottom, childTop + childHeight);
        ++yogaChildIndex;
    }

    float paddingRight = 0.0F;
    float paddingBottom = 0.0F;
    if (const auto* padding = reg.try_get<components::Padding>(entity); padding != nullptr)
    {
        paddingRight = padding->values.y();
        paddingBottom = padding->values.z();
    }

    const float newContentWidth = maxContentRight + paddingRight;
    const float newContentHeight = maxContentBottom + paddingBottom;

    if (scrollArea->contentSize.x() != newContentWidth || scrollArea->contentSize.y() != newContentHeight)
    {
        scrollArea->contentSize.x() = newContentWidth;
        scrollArea->contentSize.y() = newContentHeight;
        utils::MarkRenderDirty(reg.runtime(), detail::ToPublic(entity));
    }
}

struct LayoutTraversalFrame
{
    entt::entity entity = entt::null;
    YGNodeRef node = nullptr;
    bool postVisit = false;
};

}  // namespace

LayoutSystem::LayoutSystem(UiRuntime& runtime)
    : m_yogaConfig(YGConfigNew()),
      m_entityToNode(std::make_unique<std::unordered_map<entt::entity, YGNodeRef>>()),
      m_reg(&runtime.registry()),
      m_anchorSolver(runtime.registry()),
      m_disp(&runtime.dispatcher())
{
}

LayoutSystem::~LayoutSystem()
{
    clearYogaNodes();
    {
        YGConfigFree(m_yogaConfig);
        m_yogaConfig = nullptr;
    }
}

LayoutSystem::LayoutSystem(LayoutSystem&& other) noexcept
    : m_yogaConfig(other.m_yogaConfig),
      m_entityToNode(std::move(other.m_entityToNode)),
      m_reg(other.m_reg),
      m_anchorSolver(*other.m_reg),
      m_disp(other.m_disp)
{
    other.m_yogaConfig = nullptr;
}

LayoutSystem& LayoutSystem::operator=(LayoutSystem&& other) noexcept
{
    if (this != &other)
    {
        try
        {
            clearYogaNodes();
            if (m_yogaConfig != nullptr)
            {
                YGConfigFree(m_yogaConfig);
            }
        }
        catch (...)
        {
            m_yogaConfig = nullptr;
        }

        m_yogaConfig = other.m_yogaConfig;
        m_entityToNode = std::move(other.m_entityToNode);
        m_reg = other.m_reg;
        m_anchorSolver.rebind(*m_reg);
        m_disp = other.m_disp;
        other.m_yogaConfig = nullptr;
    }
    return *this;
}

void LayoutSystem::registerHandlersImpl()
{
    m_disp->sink<events::UpdateLayout>().connect<&LayoutSystem::update>(*this);

    // P1-4: 实体销毁时自动释放对应 YGNode（替代 O(n) cleanupInvalidNodes 扫描）
    m_onDestroyConnection =
        m_reg->onDestroy<components::Hierarchy>().template connect<&LayoutSystem::onEntityDestroyed>(*this);
}

void LayoutSystem::unregisterHandlersImpl()
{
    m_disp->sink<events::UpdateLayout>().disconnect<&LayoutSystem::update>(*this);
    m_onDestroyConnection.release();
}

void LayoutSystem::update()
{
    // 统计事件处理入口次数而非 Yoga root 数；用于识别同一调度帧内的重复布局请求。
    auto& frameContext = m_reg->getOrEmplaceInCtx<globalcontext::FrameContext>();
    ++frameContext.layoutUpdateCount;
    if (frameContext.stage != globalcontext::FrameStage::LAYOUT || frameContext.layoutUpdateCount != 1U)
    {
        return;
    }
    cleanupInvalidNodes();
    // 每帧布局前重建依赖索引：目标失效处理与“无锚点 root 跳过”都依赖它。
    m_anchorDependencies.Rebuild(*m_reg);
    if (!m_pendingAnchorInvalidations.empty())
    {
        for (const entt::entity destroyed : m_pendingAnchorInvalidations)
        {
            invalidateAnchorTargets(destroyed);
        }
        m_pendingAnchorInvalidations.clear();
    }

    std::unordered_set<entt::entity> dirtyRoots;
    auto dirtyView = m_reg->view<components::LayoutDirtyTag>();
    if (!dirtyView.empty())
    {
        for (entt::entity const entity : dirtyView)
        {
            if (!m_reg->valid(entity))
            {
                continue;
            }

            syncNodeRecursive(entity);

            const entt::entity root = findRoot(entity);
            if (m_reg->valid(root))
            {
                dirtyRoots.insert(root);
            }
        }
        m_reg->clear<components::LayoutDirtyTag>();
    }

    if (dirtyRoots.empty())
    {
        return;
    }

    for (entt::entity const root : dirtyRoots)
    {
        if (!m_reg->all_of<components::Hierarchy, components::Position, components::Size, components::RootTag>(root))
        {
            continue;
        }

        if (!m_entityToNode->contains(root))
        {
            syncNodeRecursive(root);
        }

        YGNodeRef rootNode = getOrCreateNode(root);
        if (rootNode == nullptr)
        {
            continue;
        }

        float rootWidth = YGUndefined;
        float rootHeight = YGUndefined;
        if (auto* sizeComp = m_reg->try_get<components::Size>(root); sizeComp != nullptr)
        {
            rootWidth = sizeComp->size.x();
            rootHeight = sizeComp->size.y();
        }

        YGNodeCalculateLayout(rootNode, rootWidth, rootHeight, YGDirectionLTR);
        applyYogaLayout(root, rootNode);
        measureAnchorImplicitSizes(root);
        applyAnchorLayout(root);
        applyAnchorSubtreeLayout(root);
        applyWindowCentering(root, rootWidth, rootHeight);
    }
}

namespace
{
/// 以 Yoga 测量结果更新单轴 implicit size；未产生有效测量时保持原值。
void UpdateImplicitAxis(components::ImplicitSize& implicit, float measured, bool horizontal)
{
    if (!std::isfinite(measured) || measured <= 0.0F)
    {
        return;
    }

    if (horizontal)
    {
        implicit.value.x() = measured;
        implicit.hasWidth = true;
        return;
    }

    implicit.value.y() = measured;
    implicit.hasHeight = true;
}
}  // namespace

void LayoutSystem::measureAnchorImplicitSizes(entt::entity root)
{
    const auto* anchorsOfRoot = m_anchorDependencies.AnchorsOfRoot(root);
    if (anchorsOfRoot == nullptr)
    {
        return;
    }

    for (const entt::entity entity : *anchorsOfRoot)
    {
        auto* sizeComp = m_reg->try_get<components::Size>(entity);
        if (sizeComp == nullptr)
        {
            continue;
        }

        // 只有缺少声明尺寸且策略依赖内容的轴才需要测量；显式尺寸（含显式 0）优先。
        const bool needsWidth =
            !sizeComp->hasDeclaredWidth && IsSizePolicyAuto(GetSizeAxisPolicy(sizeComp->sizePolicy, true), true);
        const bool needsHeight =
            !sizeComp->hasDeclaredHeight && IsSizePolicyAuto(GetSizeAxisPolicy(sizeComp->sizePolicy, false), false);
        if (!needsWidth && !needsHeight)
        {
            continue;
        }

        YGNodeRef node = getOrCreateNode(entity);
        if (node == nullptr)
        {
            continue;
        }

        // 已声明轴沿用声明值作为可用空间，未声明轴用 undefined 让 Yoga 按内容测量。
        // 这里刻意不读取上一帧的 computed size，保证测量结果与锚点求解结果无关。
        const float availableWidth = needsWidth ? YGUndefined : sizeComp->declaredSize.x();
        const float availableHeight = needsHeight ? YGUndefined : sizeComp->declaredSize.y();
        YGNodeCalculateLayout(node, availableWidth, availableHeight, YGDirectionLTR);

        auto& implicit = m_reg->get_or_emplace<components::ImplicitSize>(entity);
        if (needsWidth)
        {
            UpdateImplicitAxis(implicit, YGNodeLayoutGetWidth(node), true);
        }
        if (needsHeight)
        {
            UpdateImplicitAxis(implicit, YGNodeLayoutGetHeight(node), false);
        }
    }
}

void LayoutSystem::applyAnchorLayout(entt::entity root)
{
    // 该 root 没有锚点实体时直接跳过，避免为每个脏 root 扫描全局锚点 view。
    if (!m_anchorDependencies.HasAnchors(root))
    {
        return;
    }

    // 锚点求解已拆到独立 AnchorSolver；这里只负责把几何变化传播为渲染脏标记。
    // Anchor 几何在本帧已求解完成，子树由 applyAnchorSubtreeLayout 重算，
    // 因此不能再标记布局脏，否则会引发多余的整帧重排。
    const auto changed = m_anchorSolver.solve(root);
    for (const entt::entity entity : changed)
    {
        utils::MarkRenderDirty(m_reg->runtime(), detail::ToPublic(entity));
    }
}

void LayoutSystem::applyAnchorSubtreeLayout(entt::entity root)
{
    if (!m_reg->valid(root))
    {
        return;
    }

    // 无锚点的 root 不需要这一步；索引同时把遍历范围缩小到本 root。
    const auto* anchorsOfRoot = m_anchorDependencies.AnchorsOfRoot(root);
    if (anchorsOfRoot == nullptr)
    {
        return;
    }

    // Anchor 节点已从父 Flex 中移除，根节点计算不会覆盖其几何；
    // 这里用 solver 已确定的宽高作为可用空间，单独计算其内部子树。
    for (const entt::entity entity : *anchorsOfRoot)
    {
        if (!m_reg->valid(entity))
        {
            continue;
        }

        YGNodeRef node = getOrCreateNode(entity);
        if (node == nullptr)
        {
            continue;
        }

        const auto& size = m_reg->get<components::Size>(entity).size;
        YGNodeCalculateLayout(node, size.x(), size.y(), YGDirectionLTR);

        const auto* hierarchy = m_reg->try_get<components::Hierarchy>(entity);
        if (hierarchy == nullptr || hierarchy->children.empty())
        {
            continue;
        }

        std::uint32_t yogaChildIndex = 0U;
        const std::uint32_t childCount = YGNodeGetChildCount(node);
        for (const entt::entity child : hierarchy->children)
        {
            if (!IsLayoutParticipant(*m_reg, child))
            {
                continue;
            }
            // 嵌套 Anchor 子节点由本阶段的其它迭代单独求解，不占父 Flex 子索引。
            if (m_reg->any_of<components::Anchors>(child))
            {
                continue;
            }
            if (yogaChildIndex >= childCount)
            {
                break;
            }

            applyYogaLayout(child, YGNodeGetChild(node, yogaChildIndex));
            ++yogaChildIndex;
        }
    }
}

entt::entity LayoutSystem::findRoot(entt::entity entity) const
{
    entt::entity current = entity;
    int safetyCounter = 0;

    while (m_reg->valid(current) && safetyCounter++ < MAX_HIERARCHY_DEPTH)
    {
        if (m_reg->any_of<components::RootTag>(current))
        {
            return current;
        }

        const auto* hierarchy = m_reg->try_get<components::Hierarchy>(current);
        if (hierarchy == nullptr || hierarchy->parent == entt::null)
        {
            break;
        }

        current = hierarchy->parent;
    }

    return entt::null;
}

void LayoutSystem::clearYogaNodes()
{
    if (m_entityToNode == nullptr)
    {
        return;
    }

    for (auto& [entity, node] : *m_entityToNode)
    {
        (void)entity;
        if (node != nullptr)
        {
            YGNodeFree(node);
        }
    }
    m_entityToNode->clear();
}

void LayoutSystem::onEntityDestroyed(entt::entity entity)
{
    // 先登记待失效目标；实际清理推迟到 update()，避免在 on_destroy 信号内修改注册表。
    m_pendingAnchorInvalidations.push_back(entity);

    if (m_entityToNode == nullptr)
    {
        return;
    }

    const auto it = m_entityToNode->find(entity);
    if (it != m_entityToNode->end())
    {
        if (it->second != nullptr)
        {
            YGNodeFree(it->second);
        }
        m_entityToNode->erase(it);
    }
}

void LayoutSystem::invalidateAnchorTargets(entt::entity destroyed)
{
    // 公共实体句柄不带版本号，销毁后保留悬空 sibling binding 会在索引复用时误绑定；
    // 因此目标销毁后直接清除相关 binding，并记录一次 AnchorTargetLost 诊断。
    // 依赖索引把扫描范围从“全部锚点实体”缩小到“指向该目标的锚点实体”。
    const auto* dependents = m_anchorDependencies.DependentsOf(destroyed);
    if (dependents == nullptr)
    {
        return;
    }

    for (const entt::entity source : *dependents)
    {
        auto* anchorsComp = m_reg->try_get<components::Anchors>(source);
        if (anchorsComp == nullptr)
        {
            continue;
        }

        bool invalidated = false;
        for (auto& binding : anchorsComp->value.bindings)
        {
            if (binding && binding->target.sibling && detail::ToInternal(*binding->target.sibling) == destroyed)
            {
                binding.reset();
                invalidated = true;
            }
        }
        if (invalidated)
        {
            anchorsComp->value.clearUnresolved();
            anchorsComp->lastDiagnostic = AnchorDiagnostic::TargetLost;
            anchorsComp->targetLostReported = true;
            utils::MarkLayoutDirty(m_reg->runtime(), source);
        }
    }
}

/**
 * @brief 清理失效节点的安全网扫描（O(n)）
 *
 * @note 主要清理路径已迁移至 onEntityDestroyed()（O(1) 信号驱动），
 *       此方法保留作为防御性扫描，捕获信号未覆盖的边缘情况
 *       （如实体在 LayoutSystem 未注册期间被销毁）。
 */
void LayoutSystem::cleanupInvalidNodes()
{
    auto nodeIterator = m_entityToNode->begin();
    while (nodeIterator != m_entityToNode->end())
    {
        if (!m_reg->valid(nodeIterator->first))
        {
            if (nodeIterator->second != nullptr)
            {
                YGNodeFree(nodeIterator->second);
            }
            nodeIterator = m_entityToNode->erase(nodeIterator);
            continue;
        }

        ++nodeIterator;
    }
}

YGNodeRef LayoutSystem::createYogaNode() const
{
    return YGNodeNewWithConfig(m_yogaConfig);
}

YGNodeRef LayoutSystem::getOrCreateNode(entt::entity entity)
{
    const auto nodeIterator = m_entityToNode->find(entity);
    if (nodeIterator != m_entityToNode->end())
    {
        return nodeIterator->second;
    }

    YGNodeRef node = createYogaNode();
    (*m_entityToNode)[entity] = node;
    configureYogaNode(entity, node);
    return node;
}

void LayoutSystem::syncNodeRecursive(entt::entity entity)
{
    std::vector<entt::entity> pendingEntities{entity};
    while (!pendingEntities.empty())
    {
        const entt::entity current = pendingEntities.back();
        pendingEntities.pop_back();

        if (!m_reg->valid(current))
        {
            continue;
        }

        YGNodeRef node = getOrCreateNode(current);
        configureYogaNode(current, node);
        syncChildren(current, node);

        const auto* hierarchy = m_reg->try_get<components::Hierarchy>(current);
        if (hierarchy == nullptr || hierarchy->children.empty())
        {
            continue;
        }

        for (auto childIt : std::views::reverse(hierarchy->children))
        {
            if (m_reg->valid(childIt) && IsLayoutParticipant(*m_reg, childIt))
            {
                pendingEntities.push_back(childIt);
            }
        }
    }
}

void LayoutSystem::syncChildren(entt::entity entity, YGNodeRef node)
{
    const auto* hierarchy = m_reg->try_get<components::Hierarchy>(entity);

    std::vector<YGNodeRef> expectedChildren;
    if (hierarchy != nullptr && !hierarchy->children.empty())
    {
        expectedChildren.reserve(hierarchy->children.size());
        for (entt::entity const child : hierarchy->children)
        {
            // QML anchors 是独立的几何约束，不应同时占用父 Flex 的排列槽位。
            // 节点仍保留 Yoga 节点，以便其内部子树和 intrinsic size 正常测量。
            if (!IsLayoutParticipant(*m_reg, child) || m_reg->any_of<components::Anchors>(child))
            {
                continue;
            }

            YGNodeRef childNode = getOrCreateNode(child);
            if (childNode != nullptr)
            {
                expectedChildren.push_back(childNode);
            }
        }
    }

    const std::uint32_t currentCount = YGNodeGetChildCount(node);
    const bool sameCount = currentCount == static_cast<std::uint32_t>(expectedChildren.size());
    bool isStructureMatch = sameCount;
    if (isStructureMatch)
    {
        for (std::uint32_t index = 0U; index < currentCount; ++index)
        {
            if (YGNodeGetChild(node, index) != expectedChildren.at(index))
            {
                isStructureMatch = false;
                break;
            }
        }
    }

    if (isStructureMatch)
    {
        return;
    }

    YGNodeRemoveAllChildren(node);
    std::uint32_t insertIndex = 0U;
    for (YGNodeRef childNode : expectedChildren)
    {
        YGNodeRef ownerNode = YGNodeGetOwner(childNode);
        DetachFromOwnerIfNeeded(ownerNode, childNode, node);
        YGNodeInsertChild(node, childNode, insertIndex);
        ++insertIndex;
    }
}

void LayoutSystem::configureYogaNode(entt::entity entity, YGNodeRef node)
{
    ConfigureLayoutDirectionAndGap(*m_reg, entity, node);
    ConfigurePadding(*m_reg, entity, node);
    if (ConfigureSpacerNode(*m_reg, entity, node))
    {
        return;
    }

    ConfigureSizeNode(*m_reg, entity, node);
    ConfigureContainerAlignmentAndOverflow(*m_reg, entity, node);
    ConfigureLeafAutoSize(*m_reg, entity, node);
    ConfigureAbsolutePosition(*m_reg, entity, node);
}

void LayoutSystem::applyYogaLayout(entt::entity entity, YGNodeRef node)
{
    if (node == nullptr)
    {
        return;
    }

    std::vector<LayoutTraversalFrame> traversalStack;
    traversalStack.push_back({.entity = entity, .node = node, .postVisit = false});

    while (!traversalStack.empty())
    {
        const LayoutTraversalFrame frame = traversalStack.back();
        traversalStack.pop_back();

        if (frame.node == nullptr)
        {
            continue;
        }

        if (frame.postVisit)
        {
            UpdateScrollAreaContentSize(*m_reg, frame.entity, frame.node);
            continue;
        }

        UpdateEntityLayoutFromYoga(*m_reg, frame.entity, frame.node);
        if (m_reg->any_of<components::TableTag>(frame.entity))
        {
            UpdateTableCellEntityLayouts(*m_reg, frame.entity, frame.node);
        }
        traversalStack.push_back({.entity = frame.entity, .node = frame.node, .postVisit = true});

        const auto* hierarchy = m_reg->try_get<components::Hierarchy>(frame.entity);
        if (hierarchy == nullptr || hierarchy->children.empty())
        {
            continue;
        }

        std::vector<LayoutTraversalFrame> childFrames;
        childFrames.reserve(hierarchy->children.size());

        std::uint32_t yogaChildIndex = 0U;
        const std::uint32_t childCount = YGNodeGetChildCount(frame.node);
        for (entt::entity const child : hierarchy->children)
        {
            if (!IsLayoutParticipant(*m_reg, child) || m_reg->any_of<components::Anchors>(child) ||
                yogaChildIndex >= childCount)
            {
                continue;
            }

            childFrames.push_back(
                {.entity = child, .node = YGNodeGetChild(frame.node, yogaChildIndex), .postVisit = false});
            ++yogaChildIndex;
        }

        for (auto& childFrame : std::views::reverse(childFrames))
        {
            traversalStack.push_back(childFrame);
        }
    }
}

void LayoutSystem::applyWindowCentering(entt::entity root, float screenWidth, float screenHeight)
{
    auto* positionComp = m_reg->try_get<components::Position>(root);
    auto* sizeComp = m_reg->try_get<components::Size>(root);
    if (positionComp == nullptr || sizeComp == nullptr || sizeComp->size.x() <= 0.0F || sizeComp->size.y() <= 0.0F)
    {
        return;
    }

    const bool horizontalFixed = policies::HasFlag(positionComp->positionPolicy, policies::Position::H_FIXED);
    const bool verticalFixed = policies::HasFlag(positionComp->positionPolicy, policies::Position::V_FIXED);
    bool centerH = policies::HasFlag(positionComp->positionPolicy, policies::Position::H_CENTER);
    bool centerV = policies::HasFlag(positionComp->positionPolicy, policies::Position::V_CENTER);
    const bool isDefault = (positionComp->positionPolicy == policies::Position::DEFAULT);
    const bool implicitCenter = (positionComp->value.x() == 0.0F && positionComp->value.y() == 0.0F);

    if (horizontalFixed)
    {
        centerH = false;
    }
    if (verticalFixed)
    {
        centerV = false;
    }

    const bool shouldApplyFallbackCenter = !isDefault && !centerH && !centerV && implicitCenter;
    if ((isDefault || shouldApplyFallbackCenter) && !horizontalFixed)
    {
        centerH = true;
    }
    if ((isDefault || shouldApplyFallbackCenter) && !verticalFixed)
    {
        centerV = true;
    }

    if (centerH)
    {
        positionComp->value.x() = (screenWidth - sizeComp->size.x()) / 2.0F;
    }
    if (centerV)
    {
        positionComp->value.y() = (screenHeight - sizeComp->size.y()) / 2.0F;
    }
}

}  // namespace ui::systems
