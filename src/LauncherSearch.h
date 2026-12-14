#pragma once
#include <windows.h>
#include <string>
#include <utility>
#include <vector>

namespace LauncherSearch {
float Score(const std::wstring& haystack, const std::wstring& query);
std::vector<std::pair<UINT32, UINT32>> MatchRanges(const std::wstring& haystack, const std::wstring& query);
int ParseColour(const std::wstring& query);
// 0xRRGGBB -> "hsl(217, 91%, 60%)"
std::wstring FormatHsl(int rgb);
bool InTab(int tab, int category);
int AppCategory(const std::wstring& lowerNameAndId);
// Launch history bonus: log2(count + 1) halved every week, scaled and capped at 22 points.
float FrecencyScore(unsigned count, double ageHours);
// Small ranking bonus for apps in the same category as the app that was in front when the
// launcher opened (dev tools while an IDE is focused, office apps while Word is, ...).
float ContextBoost(int appCategory, int foregroundCategory);
}
