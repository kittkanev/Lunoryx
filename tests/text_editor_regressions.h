#pragma once

#include <cassert>
#include "extensions/text-editor/TextEditor.h"

struct TextEditorTestAccess {
    static const TextEditor::Lines& Highlight(TextEditor& editor, const char* text) {
        editor.SetText(text);
        editor.ColorizeInternal();
        return editor.mLines;
    }
};

inline void TestTextEditorComments() {
    TextEditor editor;
    editor.SetLanguageDefinition(TextEditor::LanguageDefinition::Lua());
    const auto& lua = TextEditorTestAccess::Highlight(editor,
        "--[[ quote \" and -- stay inside block\n"
        "still in block ]] local value = '-- text' -- real comment\n"
        "local text = \"unfinished\\\ncontinued\" -- tail\n"
        "local normal = true\n"
        "local draft = \"\\");
    assert(lua[0][0].mMultiLineComment && !lua[0][0].mComment);
    assert(lua[1][0].mMultiLineComment);
    assert(!lua[1][18].mMultiLineComment && !lua[1][32].mComment);
    assert(lua[1].back().mComment);
    assert(lua[3].back().mComment && !lua[4].back().mComment);
    assert(!lua[5].back().mComment && !lua[5].back().mMultiLineComment);

    editor.SetLanguageDefinition(TextEditor::LanguageDefinition::CPlusPlus());
    const auto& cpp = TextEditorTestAccess::Highlight(editor,
        "// /* quote \"\nint x; /* comment with // and \"\nstill block */ int y;\n");
    assert(cpp[0].back().mComment && !cpp[0].back().mMultiLineComment);
    assert(!cpp[1][0].mComment && !cpp[1][0].mMultiLineComment);
    assert(cpp[1].back().mMultiLineComment);
    assert(cpp[2][0].mMultiLineComment && !cpp[2].back().mMultiLineComment);
}
