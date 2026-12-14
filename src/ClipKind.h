#pragma once
#include <string>

// Category of a copied text, used to label and filter clipboard entries.
enum class ClipKind { Text, Link, Color, Code, Image, Files };

namespace ClipClassify {
// Classifies plain text (images and file lists are classified by the clipboard format itself).
ClipKind Text(const std::wstring& text);
const wchar_t* Label(ClipKind kind);
}  // namespace ClipClassify
