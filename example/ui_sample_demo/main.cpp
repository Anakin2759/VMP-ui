#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <exception>
#include <span>
#include <utility>

#include <ui.hpp>

namespace
{
void WriteStderr(const char* text) noexcept
{
    if (text == nullptr)
    {
        return;
    }
    const auto size = std::strlen(text);
    if (std::fwrite(text, 1U, size, stderr) != size)
    {
        std::clearerr(stderr);
    }
}

ui::entity RequireButton(ui::Result<ui::EntityHandle> result)
{
    if (!result)
    {
        ui::log::Error("Create sample button failed: {}", result.error().ToString());
        return ui::null_entity;
    }
    return result->raw;
}
}  // namespace

int main(int argc, char* argv[]) noexcept
{
    try
    {
        auto appResult = ui::factory::CreateApplication(std::span<char*>(argv, argc));
        if (!appResult)
        {
            WriteStderr("UI initialization failed: ");
            WriteStderr(appResult.error().ToString().c_str());
            WriteStderr("\n");
            return EXIT_FAILURE;
        }

        auto app = std::move(*appResult);
        auto windowResult = ui::factory::CreateWindow("VMP-ui Sample", "sampleWindow");
        if (!windowResult)
        {
            WriteStderr("Window creation failed: ");
            WriteStderr(windowResult.error().ToString().c_str());
            WriteStderr("\n");
            return EXIT_FAILURE;
        }

        using namespace ui::chains;
        const auto window = windowResult->raw;
        window | Size(640.0F, 480.0F) | BackgroundColor({0.08F, 0.10F, 0.14F, 1.0F});

        // ============ 锚点系统演示 ============
        // 1. 左侧边栏：固定宽度 200px，垂直填充窗口
        const auto sidebar = ui::factory::CreateVBoxLayout("sidebar");
        sidebar | Size(200.0F, 0.0F) |
            Padding(16.0F) | Spacing(12.0F) |
            BackgroundColor({0.10F, 0.12F, 0.16F, 1.0F});

        const auto sidebarTitle = ui::factory::CreateLabel("Sidebar", "sidebarTitle");
        sidebarTitle | SizePolicy(ui::policies::Size::H_EXPANDING | ui::policies::Size::V_FIXED) |
            Size(0.0F, 28.0F) | FontSize(18.0F) | TextColor({0.90F, 0.93F, 1.0F, 1.0F});

        const auto btn1 = RequireButton(ui::factory::CreateButton("Option 1", "opt1"));
        btn1 | SizePolicy(ui::policies::Size::H_EXPANDING | ui::policies::Size::V_FIXED) |
            Size(0.0F, 36.0F) | BackgroundColor({0.15F, 0.18F, 0.24F, 1.0F});

        const auto btn2 = RequireButton(ui::factory::CreateButton("Option 2", "opt2"));
        btn2 | SizePolicy(ui::policies::Size::H_EXPANDING | ui::policies::Size::V_FIXED) |
            Size(0.0F, 36.0F) | BackgroundColor({0.15F, 0.18F, 0.24F, 1.0F});

        const auto btn3 = RequireButton(ui::factory::CreateButton("Option 3", "opt3"));
        btn3 | SizePolicy(ui::policies::Size::H_EXPANDING | ui::policies::Size::V_FIXED) |
            Size(0.0F, 36.0F) | BackgroundColor({0.15F, 0.18F, 0.24F, 1.0F});

        sidebar | AddChild(sidebarTitle) | AddChild(btn1) | AddChild(btn2) | AddChild(btn3);

        // 2. 右侧主内容区：左边贴 sidebar，其余三边贴窗口
        const auto content = ui::factory::CreateVBoxLayout("content");
        content | Padding(24.0F) | Spacing(14.0F) |
            BackgroundColor({0.11F, 0.14F, 0.20F, 0.96F});

        const auto demoTitle = ui::factory::CreateLabel("Anchor System Demo", "demoTitle");
        demoTitle | SizePolicy(ui::policies::Size::H_EXPANDING | ui::policies::Size::V_FIXED) |
            Size(0.0F, 40.0F) | FontSize(24.0F) |
            TextColor({0.92F, 0.95F, 1.0F, 1.0F}) |
            TextAlignment(ui::policies::Alignment::LEFT | ui::policies::Alignment::VCENTER);

        const auto hint = ui::factory::CreateLabel(
            "Try resizing the window - sidebar stays 200px, content fills remaining space!",
            "hint");
        hint | SizePolicy(ui::policies::Size::H_EXPANDING | ui::policies::Size::V_FIXED) |
            Size(0.0F, 60.0F) | FontSize(14.0F) |
            TextColor({0.62F, 0.68F, 0.78F, 1.0F}) |
            ui::chains::Chain{[](ui::entity e) {
                (void)ui::text::SetTextWordWrap(e, ui::policies::TextWrap::WORD);
            }};

        const auto edit = ui::factory::CreateLineEdit("", "Type here...", "edit");
        edit | SizePolicy(ui::policies::Size::H_EXPANDING | ui::policies::Size::V_FIXED) |
            Size(0.0F, 40.0F) | Padding(10.0F) | FontSize(15.0F) |
            BackgroundColor({0.14F, 0.17F, 0.23F, 1.0F}) |
            BorderRadius(6.0F) | BorderColor({0.30F, 0.38F, 0.52F, 1.0F}) |
            BorderThickness(1.0F);

        const auto submitBtn = RequireButton(ui::factory::CreateButton("Submit", "submitBtn"));
        submitBtn | SizePolicy(ui::policies::Size::H_EXPANDING | ui::policies::Size::V_FIXED) |
            Size(0.0F, 42.0F) | BackgroundColor({0.20F, 0.48F, 0.86F, 1.0F}) |
            BorderRadius(6.0F) |
            OnClick([edit]() {
                ui::log::Info("Submitted: {}", ui::text::GetTextEditContent(edit));
            });

        content | AddChild(demoTitle) | AddChild(hint) | AddChild(edit) | AddChild(submitBtn);

        // ⚠️ 关键：必须先把 sidebar 和 content 加入 window（建立父子关系），
        //         之后才能设置兄弟锚点和父节点锚点，否则 ValidateAnchorSet 会失败。
        window | AddChild(sidebar) | AddChild(content);

        // 现在 sidebar 和 content 都是 window 的子节点，可以安全设置锚点
        sidebar | ui::chains::Chain{[](ui::entity e) {
            // 左/上/下 锚定到父窗口，宽度 200px 由 Size() 决定（无右锚 = 单边 = 保留声明宽度）
            (void)ui::layout::SetAnchor(e, ui::AnchorLine::Left,   ui::AnchorTarget::Parent(), 0.0F);
            (void)ui::layout::SetAnchor(e, ui::AnchorLine::Top,    ui::AnchorTarget::Parent(), 0.0F);
            (void)ui::layout::SetAnchor(e, ui::AnchorLine::Bottom, ui::AnchorTarget::Parent(), 0.0F);
        }};

        content | ui::chains::Chain{[sidebar](ui::entity e) {
            // 左边贴到 sidebar 的右边（兄弟锚点，sidebar 和 content 此时已同父）
            (void)ui::layout::SetAnchor(e, ui::AnchorLine::Left,
                ui::AnchorTarget::Sibling(sidebar), ui::AnchorLine::Right, 0.0F);
            // 右/上/下 锚定到父窗口，三边 + 左边兄弟锚 = 完整约束 → 自动算宽高
            (void)ui::layout::SetAnchor(e, ui::AnchorLine::Right,  ui::AnchorTarget::Parent(), 0.0F);
            (void)ui::layout::SetAnchor(e, ui::AnchorLine::Top,    ui::AnchorTarget::Parent(), 0.0F);
            (void)ui::layout::SetAnchor(e, ui::AnchorLine::Bottom, ui::AnchorTarget::Parent(), 0.0F);
        }};

        window | Show();
        app->exec();
        return EXIT_SUCCESS;
    }
    catch (const std::exception& exception)
    {
        WriteStderr(exception.what());
        WriteStderr("\n");
        return EXIT_FAILURE;
    }
}
