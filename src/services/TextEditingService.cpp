/**
 * ************************************************************************
 *
 * @file TextEditingService.cpp
 * @brief TextEdit 编辑命令服务
 *
 * ************************************************************************
 */

#include "services/TextEditingService.hpp"

#include <algorithm>
#include <string>

#include "common/Tags.hpp"
#include "common/components/Data.hpp"
#include "core/TextUtils.hpp"
#include "helper/Helper.hpp"
#include "utils/Registry.hpp"

namespace ui::services
{

namespace
{

struct TextEditSelectionOps
{
    static void clear(components::TextEdit& edit)
    {
        edit.hasSelection = false;
        edit.selectionStart = 0;
        edit.selectionEnd = 0;
    }

    static void eraseSelection(components::TextEdit& edit)
    {
        if (!edit.hasSelection)
            return;

        size_t start = edit.selectionStart;
        size_t end = edit.selectionEnd;
        edit.buffer.erase(start, end - start);
        edit.cursorPosition = start;
        clear(edit);
    }

    static void selectAll(components::TextEdit& edit)
    {
        if (edit.buffer.empty())
            return;

        edit.hasSelection = true;
        edit.selectionStart = 0;
        edit.selectionEnd = edit.buffer.size();
        edit.cursorPosition = edit.selectionEnd;
    }
};

struct TextEditModeOps
{
    static bool isMultiline(const components::TextEdit& edit)
    {
        const auto modeValue = static_cast<uint8_t>(edit.inputMode);
        const auto multilineFlag = static_cast<uint8_t>(policies::TextFlag::MULTILINE);
        return (modeValue & multilineFlag) != 0;
    }

    static void normalizeInputForMode(std::string& input, const components::TextEdit& edit)
    {
        if (isMultiline(edit))
            return;

        input.erase(std::remove(input.begin(), input.end(), '\n'), input.end());
        input.erase(std::remove(input.begin(), input.end(), '\r'), input.end());
    }
};

struct TextEditContentOps
{
    static void syncTextContent(components::TextEdit& edit, components::Text& textComp)
    {
        textComp.content = edit.buffer;
    }

    static void notifyTextChanged(components::TextEdit& edit)
    {
        if (edit.onTextChanged)
        {
            edit.onTextChanged(edit.buffer);
        }
    }

    static void applyContentChange(Registry& reg, entt::entity entity, components::TextEdit& edit,
                                   components::Text& textComp)
    {
        syncTextContent(edit, textComp);
        ui::utils::MarkLayoutAndVisualChanged(reg.runtime(), ui::detail::ToPublic(entity));
        notifyTextChanged(edit);
    }

    static bool insertText(Registry& reg, entt::entity entity, components::TextEdit& edit, components::Text& textComp,
                           std::string input)
    {
        if (input.empty())
            return false;

        TextEditModeOps::normalizeInputForMode(input, edit);
        if (input.empty())
            return false;

        if (edit.hasSelection)
        {
            TextEditSelectionOps::eraseSelection(edit);
        }

        if (edit.insertMode)
        {
            // 插入模式：在光标位置插入文本
            if (edit.buffer.size() + input.size() > edit.maxLength)
            {
                size_t available = edit.maxLength - edit.buffer.size();
                if (available == 0)
                    return false;
                input = input.substr(0, available);
            }

            edit.buffer.insert(edit.cursorPosition, input);
            edit.cursorPosition += input.size();
        }
        else
        {
            // 覆盖模式：替换光标后的字符
            const size_t remaining = edit.buffer.size() - edit.cursorPosition;
            const size_t inputSize = input.size();

            if (inputSize <= remaining)
            {
                // 输入文本完全覆盖现有字符
                edit.buffer.replace(edit.cursorPosition, inputSize, input);
                edit.cursorPosition += inputSize;
            }
            else
            {
                // 输入文本部分覆盖 + 部分追加
                edit.buffer.replace(edit.cursorPosition, remaining, input.substr(0, remaining));
                const size_t appendSize = inputSize - remaining;
                const size_t newSize = edit.buffer.size() + appendSize;
                
                if (newSize <= edit.maxLength)
                {
                    edit.buffer.append(input.substr(remaining));
                    edit.cursorPosition += inputSize;
                }
                else
                {
                    const size_t available = edit.maxLength - edit.buffer.size();
                    if (available > 0)
                    {
                        edit.buffer.append(input.substr(remaining, available));
                        edit.cursorPosition += remaining + available;
                    }
                    else
                    {
                        edit.cursorPosition += remaining;
                    }
                }
            }
        }

        applyContentChange(reg, entity, edit, textComp);
        return true;
    }

    static bool handleDeletionKey(Registry& reg, entt::entity entity, components::TextEdit& edit,
                                  components::Text& textComp,
                                  SDL_Keycode key)
    {
        if (key == SDLK_BACKSPACE)
        {
            if (edit.hasSelection)
            {
                TextEditSelectionOps::eraseSelection(edit);
            }
            else if (edit.cursorPosition > 0)
            {
                const size_t prevPosition = utils::PrevCharPos(edit.buffer, edit.cursorPosition);
                edit.buffer.erase(prevPosition, edit.cursorPosition - prevPosition);
                edit.cursorPosition = prevPosition;
            }

            applyContentChange(reg, entity, edit, textComp);
            return true;
        }

        if (key == SDLK_DELETE)
        {
            if (edit.hasSelection)
            {
                TextEditSelectionOps::eraseSelection(edit);
            }
            else if (edit.cursorPosition < edit.buffer.size())
            {
                const size_t nextPosition = utils::NextCharPos(edit.buffer, edit.cursorPosition);
                edit.buffer.erase(edit.cursorPosition, nextPosition - edit.cursorPosition);
            }

            applyContentChange(reg, entity, edit, textComp);
            return true;
        }

        return false;
    }

    static bool handleReturnKey(Registry& reg, entt::entity entity, components::TextEdit& edit,
                                components::Text& textComp)
    {
        if (TextEditModeOps::isMultiline(edit))
        {
            return insertText(reg, entity, edit, textComp, "\n");
        }

        if (edit.onSubmit)
        {
            edit.onSubmit();
        }

        if (!edit.hasSelection)
            return true;

        TextEditSelectionOps::eraseSelection(edit);
        applyContentChange(reg, entity, edit, textComp);
        return true;
    }
};

struct TextEditClipboardOps
{
    static void copySelection(const components::TextEdit& edit)
    {
        if (!edit.hasSelection)
            return;

        std::string selectedText = edit.buffer.substr(edit.selectionStart, edit.selectionEnd - edit.selectionStart);
        SDL_SetClipboardText(selectedText.c_str());
    }

    static bool pasteText(components::TextEdit& edit)
    {
        if (!SDL_HasClipboardText())
            return false;

        char* clipboardText = SDL_GetClipboardText();
        if (clipboardText == nullptr)
            return false;

        std::string text(clipboardText);
        SDL_free(clipboardText);
        if (text.empty())
            return false;

        TextEditModeOps::normalizeInputForMode(text, edit);
        if (text.empty())
            return false;

        if (edit.hasSelection)
        {
            TextEditSelectionOps::eraseSelection(edit);
        }

        if (edit.buffer.size() + text.size() > edit.maxLength)
        {
            size_t available = edit.maxLength - edit.buffer.size();
            if (available == 0)
                return false;
            text = text.substr(0, available);
        }

        edit.buffer.insert(edit.cursorPosition, text);
        edit.cursorPosition += text.size();
        return true;
    }
};

struct TextEditNavigationOps
{
    static void moveCursorLeft(components::TextEdit& edit, bool extend)
    {
        if (edit.cursorPosition <= 0)
            return;

        size_t newPos = utils::PrevCharPos(edit.buffer, edit.cursorPosition);
        if (extend)
        {
            if (!edit.hasSelection)
            {
                edit.hasSelection = true;
                edit.selectionStart = edit.cursorPosition;
                edit.selectionEnd = edit.cursorPosition;
            }

            edit.cursorPosition = newPos;
            if (edit.cursorPosition < edit.selectionStart)
            {
                edit.selectionStart = edit.cursorPosition;
            }
            else
            {
                edit.selectionEnd = edit.cursorPosition;
            }
            return;
        }

        edit.cursorPosition = newPos;
    }

    static void moveCursorRight(components::TextEdit& edit, bool extend)
    {
        if (edit.cursorPosition >= edit.buffer.size())
            return;

        size_t newPos = utils::NextCharPos(edit.buffer, edit.cursorPosition);
        if (extend)
        {
            if (!edit.hasSelection)
            {
                edit.hasSelection = true;
                edit.selectionStart = edit.cursorPosition;
                edit.selectionEnd = edit.cursorPosition;
            }

            edit.cursorPosition = newPos;
            if (edit.cursorPosition > edit.selectionEnd)
            {
                edit.selectionEnd = edit.cursorPosition;
            }
            else
            {
                edit.selectionStart = edit.cursorPosition;
            }
            return;
        }

        edit.cursorPosition = newPos;
    }

    static void moveCursorToLineStart(components::TextEdit& edit, bool extend)
    {
        size_t lineStart = edit.cursorPosition;
        while (lineStart > 0 && edit.buffer[lineStart - 1] != '\n')
        {
            lineStart--;
        }

        if (extend)
        {
            if (!edit.hasSelection)
            {
                edit.hasSelection = true;
                edit.selectionEnd = edit.cursorPosition;
            }
            edit.selectionStart = lineStart;
        }

        edit.cursorPosition = lineStart;
    }

    static void moveCursorToLineEnd(components::TextEdit& edit, bool extend)
    {
        size_t lineEnd = edit.cursorPosition;
        while (lineEnd < edit.buffer.size() && edit.buffer[lineEnd] != '\n')
        {
            lineEnd++;
        }

        if (extend)
        {
            if (!edit.hasSelection)
            {
                edit.hasSelection = true;
                edit.selectionStart = edit.cursorPosition;
            }
            edit.selectionEnd = lineEnd;
        }

        edit.cursorPosition = lineEnd;
    }

    static bool handleHorizontal(Registry& reg, entt::entity entity, components::TextEdit& edit, SDL_Keycode key,
                                 bool shift)
    {
        if (key == SDLK_LEFT)
        {
            if (shift)
            {
                moveCursorLeft(edit, true);
            }
            else if (edit.hasSelection)
            {
                edit.cursorPosition = edit.selectionStart;
                TextEditSelectionOps::clear(edit);
            }
            else
            {
                moveCursorLeft(edit, false);
            }

            ui::utils::MarkVisualChanged(reg.runtime(), ui::detail::ToPublic(entity));
            return true;
        }

        if (key == SDLK_RIGHT)
        {
            if (shift)
            {
                moveCursorRight(edit, true);
            }
            else if (edit.hasSelection)
            {
                edit.cursorPosition = edit.selectionEnd;
                TextEditSelectionOps::clear(edit);
            }
            else
            {
                moveCursorRight(edit, false);
            }

            ui::utils::MarkVisualChanged(reg.runtime(), ui::detail::ToPublic(entity));
            return true;
        }

        return false;
    }

    static bool handleBoundary(Registry& reg, entt::entity entity, components::TextEdit& edit, SDL_Keycode key,
                               bool shift)
    {
        if (key == SDLK_HOME)
        {
            if (shift)
            {
                moveCursorToLineStart(edit, true);
            }
            else
            {
                TextEditSelectionOps::clear(edit);
                moveCursorToLineStart(edit, false);
            }

            ui::utils::MarkVisualChanged(reg.runtime(), ui::detail::ToPublic(entity));
            return true;
        }

        if (key == SDLK_END)
        {
            if (shift)
            {
                moveCursorToLineEnd(edit, true);
            }
            else
            {
                TextEditSelectionOps::clear(edit);
                moveCursorToLineEnd(edit, false);
            }

            ui::utils::MarkVisualChanged(reg.runtime(), ui::detail::ToPublic(entity));
            return true;
        }

        return false;
    }

    static bool handleVertical(Registry& reg, entt::entity entity, components::TextEdit& edit, SDL_Keycode key,
                               bool shift)
    {
        if (!TextEditModeOps::isMultiline(edit))
            return false;

        if (key == SDLK_UP)
        {
            if (shift)
            {
                moveCursorToLineStart(edit, true);
            }
            else
            {
                TextEditSelectionOps::clear(edit);
                moveCursorToLineStart(edit, false);
            }

            ui::utils::MarkVisualChanged(reg.runtime(), ui::detail::ToPublic(entity));
            return true;
        }

        if (key == SDLK_DOWN)
        {
            if (shift)
            {
                moveCursorToLineEnd(edit, true);
            }
            else
            {
                TextEditSelectionOps::clear(edit);
                moveCursorToLineEnd(edit, false);
            }

            ui::utils::MarkVisualChanged(reg.runtime(), ui::detail::ToPublic(entity));
            return true;
        }

        return false;
    }
};

bool HandleReadOnlyShortcut(Registry& reg, entt::entity entity, components::TextEdit& edit, SDL_Keycode key, bool ctrl)
{
    if (ctrl && key == SDLK_C)
    {
        if (edit.hasSelection)
        {
            TextEditClipboardOps::copySelection(edit);
        }
        return true;
    }

    if (ctrl && key == SDLK_A)
    {
        TextEditSelectionOps::selectAll(edit);
        ui::utils::MarkVisualChanged(reg.runtime(), ui::detail::ToPublic(entity));
        return true;
    }

    return false;
}

bool HandleClipboardShortcut(Registry& reg, entt::entity entity, components::TextEdit& edit,
                             components::Text& textComp,
                             SDL_Keycode key, bool ctrl)
{
    if (ctrl && key == SDLK_X)
    {
        if (!edit.hasSelection)
            return true;

        TextEditClipboardOps::copySelection(edit);
        TextEditSelectionOps::eraseSelection(edit);
        TextEditContentOps::applyContentChange(reg, entity, edit, textComp);
        return true;
    }

    if (ctrl && key == SDLK_V)
    {
        if (!TextEditClipboardOps::pasteText(edit))
            return true;
        TextEditContentOps::applyContentChange(reg, entity, edit, textComp);
        return true;
    }

    return false;
}

}  // namespace

void TextEditingService::handleTextInput(Registry& reg, const std::string& rawText)
{
    auto view = reg.view<components::FocusedTag, components::TextEdit, components::Text>();
    for (auto entity : view)
    {
        if (!reg.any_of<components::TextEditTag>(entity))
            continue;

        auto& edit = view.get<components::TextEdit>(entity);
        if (policies::HasFlag(edit.inputMode, policies::TextFlag::READ_ONLY))
            continue;

        auto& textComp = view.get<components::Text>(entity);
        TextEditContentOps::insertText(reg, entity, edit, textComp, rawText);
    }
}

void TextEditingService::handleKeyDown(Registry& reg, SDL_Keycode key, SDL_Keymod modState)
{
    auto view = reg.view<components::FocusedTag, components::TextEdit, components::Text>();
    for (auto entity : view)
    {
        if (!reg.any_of<components::TextEditTag>(entity))
            continue;

        auto& edit = view.get<components::TextEdit>(entity);
        const bool ctrl = (modState & SDL_KMOD_CTRL) != 0;
        const bool shift = (modState & SDL_KMOD_SHIFT) != 0;

        if (HandleReadOnlyShortcut(reg, entity, edit, key, ctrl))
            continue;
        if (policies::HasFlag(edit.inputMode, policies::TextFlag::READ_ONLY))
            continue;

        auto& textComp = view.get<components::Text>(entity);
        if (HandleClipboardShortcut(reg, entity, edit, textComp, key, ctrl))
            continue;
        if (TextEditContentOps::handleDeletionKey(reg, entity, edit, textComp, key))
            continue;
        if (key == SDLK_INSERT)
        {
            // INSERT 键切换插入/覆盖模式
            edit.insertMode = !edit.insertMode;
            continue;
        }
        if (TextEditNavigationOps::handleHorizontal(reg, entity, edit, key, shift))
            continue;
        if (TextEditNavigationOps::handleBoundary(reg, entity, edit, key, shift))
            continue;
        if (TextEditNavigationOps::handleVertical(reg, entity, edit, key, shift))
            continue;
        if (key == SDLK_RETURN)
        {
            TextEditContentOps::handleReturnKey(reg, entity, edit, textComp);
        }
    }
}

}  // namespace ui::services