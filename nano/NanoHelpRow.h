/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Rows of button prompts: which prompts each of an ES-DE theme's helpsystem elements shows, and how
// the rows of a view share the screen's width so that no prompt is cut, doubled or covered. A row that
// already fits is never touched. No Android code: host tested (NanoHelpRow_test).
#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace nanohelprow {

using Prompt = std::pair<std::string, std::string>;   // icon id, label
using Prompts = std::vector<Prompt>;

inline bool shows(const Prompts& row, const std::string& id) {
    return std::any_of(row.begin(), row.end(), [&](const Prompt& p) { return p.first == id; });
}

// The prompts of `all` a helpsystem's <entries> lets through, one per icon, in ES-DE's fixed button
// order (Window::setHelpPrompts, HelpComponent::updateGrid). No entries, or "all", lets every one through.
inline Prompts themePrompts(const std::string& entries, const Prompts& all) {
    std::vector<std::string> ids;
    std::string cur;
    for (size_t i = 0; i <= entries.size(); i++) {
        const char ch = i < entries.size() ? entries[i] : ',';
        if (ch == ',' || isspace((unsigned char)ch)) {
            if (!cur.empty()) ids.push_back(cur);
            cur.clear();
        } else {
            cur.push_back((char)tolower((unsigned char)ch));
        }
    }
    const bool any = ids.empty() || std::find(ids.begin(), ids.end(), "all") != ids.end();
    Prompts out;
    for (const Prompt& p : all)
        if ((any || std::find(ids.begin(), ids.end(), p.first) != ids.end()) && !shows(out, p.first)) out.push_back(p);
    static const char* const kOrder[] = {"back", "start", "a", "b", "x", "y", "l", "r", "lt", "rt", "left/right",
                                         "down", "up", "up/down", "up/down/left/right", "ltrt", "lr",
                                         "thumbstickclick"};
    auto rank = [&](const std::string& id) {
        return std::find_if(std::begin(kOrder), std::end(kOrder), [&](const char* k) { return id == k; }) - kOrder;
    };
    std::stable_sort(out.begin(), out.end(), [&](const Prompt& a, const Prompt& b) { return rank(a.first) < rank(b.first); });
    return out;
}

// Nano's own prompts, which show whatever the theme's entries say. rows: each helpsystem element's
// themePrompts, in drawing order; seen: whether that element is visible at all. With one visible element
// they end its row (a theme that lists one already has it moved there). With several, a prompt stands in
// one element only: the theme's own stay where they are, and Nano's others end the row that has A
// (Select), else the last visible one.
inline void addOwn(std::vector<Prompts>& rows, const std::vector<bool>& seen, const Prompts& own) {
    std::vector<size_t> vis;
    for (size_t i = 0; i < rows.size(); i++)
        if (i < seen.size() && seen[i]) vis.push_back(i);
    if (vis.empty()) return;
    auto drop = [](Prompts& row, const std::string& id) {
        row.erase(std::remove_if(row.begin(), row.end(), [&](const Prompt& p) { return p.first == id; }), row.end());
    };
    if (vis.size() == 1) {
        for (const Prompt& p : own) { drop(rows[vis[0]], p.first); rows[vis[0]].push_back(p); }
        return;
    }
    for (size_t i = 1; i < vis.size(); i++)
        for (size_t j = 0; j < i; j++)
            for (const Prompt& p : rows[vis[j]]) drop(rows[vis[i]], p.first);
    size_t target = vis.back();
    for (size_t i : vis) if (shows(rows[i], "a")) target = i;
    for (const Prompt& p : own) {
        const bool there = std::any_of(vis.begin(), vis.end(), [&](size_t i) { return shows(rows[i], p.first); });
        if (!there) rows[target].push_back(p);
    }
}

// How much each prompt of a row is worth when there is no room for all: the least goes first. Directions
// are the first to go (everyone tries them), then a second button for the same thing (B and Start both
// CLOSE MENU), then Random, View Media, Favorites, Back; Select (Options, Search), Start (Menu) and A stay
// the longest.
inline std::vector<int> worth(const Prompts& row) {
    static const char* const kLeast[] = {"up/down", "up/down/left/right", "left/right", "lr", "ltrt", "l", "r", "lt",
                                         "rt", "down", "up", "thumbstickclick", "x", "y", "b", "back", "start", "a"};
    std::vector<int> out;
    for (const Prompt& p : row) {
        int w = (int)(std::find_if(std::begin(kLeast), std::end(kLeast), [&](const char* k) { return p.first == k; }) - kLeast);
        if (w == (int)(std::end(kLeast) - std::begin(kLeast))) w = 0;
        out.push_back(w);
    }
    for (size_t i = 1; i < row.size(); i++)
        for (size_t j = 0; j < i; j++)
            if (row[j].second == row[i].second) out[i] = std::min(out[i], 0);
    return out;
}

// One row, in device pixels at the theme's size.
struct Row {
    struct Item { float icon = 0.0f, label = 0.0f; int worth = 0; };   // icon 0: none is drawn
    std::vector<Item> items;
    float anchor = 0.0f, origin = 0.0f;       // the row's x is anchor - origin * its width
    float top = 0.0f, height = 0.0f;
    bool plate = false;                       // a background, reaching pad* past the row
    float padL = 0.0f, padR = 0.0f, padT = 0.0f, padB = 0.0f;
    float entrySp = 0.0f, iconSp = 0.0f;      // between prompts; between an icon and its label
    float minScale = 1.0f;                    // the smallest readable size (minScale below)

    // What fit found: the prompts to draw, by index, and how. 1, 1 and every prompt when all is well.
    std::vector<int> shown;
    float scale = 1.0f, x = 0.0f, width = 0.0f;
    float entryGap = 0.0f, iconGap = 0.0f;    // entrySp and iconSp as they are to be drawn
};

// Something else on the screen that a row must not run into: the theme's clock, its status icons.
struct Box { float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f; };

// A theme may draw one row twice, a pixel apart, as a glow or a shadow (ES-DWEE): the same prompts in the
// same size at the same place. For each row the earlier one it repeats, else -1; it shows what that one
// shows, instead of being taken for a second row that runs into it. tol: how far apart they may be.
inline std::vector<int> echoes(const std::vector<Row>& rows, const std::vector<Prompts>& prompts,
                               const std::vector<bool>& seen, float tol) {
    std::vector<int> out(rows.size(), -1);
    auto near = [](float a, float b, float d) { return a - b <= d && b - a <= d; };
    for (size_t i = 1; i < rows.size(); i++)
        for (size_t j = 0; j < i && out[i] < 0; j++)
            if (seen[i] && seen[j] && out[j] < 0 && prompts[i] == prompts[j]
                && near(rows[i].anchor, rows[j].anchor, tol) && near(rows[i].top, rows[j].top, tol)
                && near(rows[i].origin, rows[j].origin, 0.001f) && near(rows[i].height, rows[j].height, 0.5f)
                && near(rows[i].minScale, rows[j].minScale, 0.001f))
                out[i] = (int)j;
    return out;
}

// The smallest size of a label drawn textPx tall on a screen `unit` pixels on its short side: that of
// Nano's own help bars (2.6 % of it: 12.5 px at 480), and never less than 70 % of the theme's.
inline float minScale(float textPx, float unit) {
    if (textPx <= 0.0f) return 1.0f;
    return std::min(1.0f, std::max(0.7f, unit * 0.026f / textPx));
}

// Fits the rows of one screen W wide. Rows beside each other are handled together and look alike. While
// one runs off the screen, comes closer than gap to another row, or touches a box (then it keeps gap from
// it): the spacing tightens to a half (between prompts, not below two fifths of the row's height), then
// everything shrinks to minScale, then whole prompts go, the least worth first; the rest is then as large
// as it can be. A lone prompt may shrink to a half. labelW(row, item, scale) measures a label. rows are in
// drawing order.
template <typename LabelW>
void fit(std::vector<Row>& rows, const std::vector<Box>& boxes, float W, float gap, const LabelW& labelW) {
    struct Step { float spacing, scale; };
    static const Step kSteps[] = {{1.0f, 1.0f}, {0.75f, 1.0f}, {0.5f, 1.0f}, {0.5f, 0.95f}, {0.5f, 0.9f},
                                  {0.5f, 0.85f}, {0.5f, 0.8f}, {0.5f, 0.75f}, {0.5f, 0.7f},
                                  {0.5f, 0.65f}, {0.5f, 0.6f}, {0.5f, 0.55f}, {0.5f, 0.5f}};   // from 0.65: a lone prompt
    constexpr int kNumSteps = (int)(sizeof(kSteps) / sizeof(kSteps[0])), kLast = 8;
    constexpr float kSlack = 0.5f;   // rounding
    const int n = (int)rows.size();
    std::vector<std::vector<float>> width(n);   // by item and step; measured once, when first needed

    auto scaleAt = [&](const Row& r, int s) { return s > kLast ? kSteps[s].scale : std::max(kSteps[s].scale, r.minScale); };
    auto place = [&](int i, int s) {
        Row& r = rows[i];
        r.scale = scaleAt(r, s);
        const float sp = kSteps[s].spacing;
        r.iconGap = r.iconSp * sp * r.scale;
        r.entryGap = std::max(r.entrySp * sp, std::min(r.entrySp, r.height * 0.4f)) * r.scale;
        if (width[i].empty()) width[i].assign(r.items.size() * kNumSteps, -1.0f);
        r.width = 0.0f;
        for (int k : r.shown) {
            float& w = width[i][(size_t)k * kNumSteps + s];
            if (w < 0.0f) w = r.scale == 1.0f ? r.items[k].label : labelW(i, k, r.scale);
            r.width += (r.items[k].icon > 0.0f ? r.items[k].icon * r.scale + r.iconGap : 0.0f) + w;
        }
        if (r.shown.size() > 1) r.width += r.entryGap * (float)(r.shown.size() - 1);
        r.x = r.anchor - r.origin * r.width;
    };
    // A plate reaching far past its row is a band across the screen, not a pill around it.
    auto pad = [&](const Row& r, float p) { return r.plate && p <= W * 0.05f ? p : 0.0f; };
    auto left = [&](const Row& r) { return r.x - pad(r, r.padL); };
    auto right = [&](const Row& r) { return r.x + r.width + pad(r, r.padR); };
    // The prompts must be on the screen, and the plate too on a side that moves with the row's width:
    // where the theme anchors it, a plate may run off the edge on purpose.
    auto offScreen = [&](const Row& r) {
        return r.x < -kSlack || r.x + r.width > W + kSlack || (r.origin > 0.0f && left(r) < -kSlack)
            || (r.origin < 1.0f && right(r) > W + kSlack);
    };
    auto hitsBox = [&](const Row& r, const Box& b, float need) {
        return b.y < r.top + r.height && r.top < b.y + b.h && b.x < right(r) + need && left(r) < b.x + b.w + need;
    };
    // Rows one above the other are apart, though their plates may meet: only a plate that is drawn later
    // and reaches over the other row's prompts would cover them.
    auto sameLine = [&](int i, int j) {
        const Row& a = rows[std::min(i, j)];
        const Row& b = rows[std::max(i, j)];
        const float bt = b.plate ? b.padT : 0.0f, bb = b.plate ? b.padB : 0.0f;
        return a.top < b.top + b.height + bb && b.top - bt < a.top + a.height;
    };
    auto hitsRow = [&](const Row& a, const Row& b) {
        const float need = a.plate && b.plate ? gap : std::max(gap, std::max(a.entryGap, b.entryGap));
        return left(a) < right(b) + need - kSlack && left(b) < right(a) + need - kSlack;
    };

    std::vector<int> line(n);
    for (int i = 0; i < n; i++) line[i] = i;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < i; j++)
            if (line[i] != line[j] && sameLine(i, j)) {
                const int from = line[i], to = line[j];
                for (int& l : line) if (l == from) l = to;
            }

    for (int g = 0; g < n; g++) {
        std::vector<int> at;
        for (int i = 0; i < n; i++) if (line[i] == g) at.push_back(i);
        if (at.empty()) continue;
        // A box even the row's best prompt alone would touch stands where the theme put the row: left out.
        std::vector<std::vector<int>> avoid(at.size());
        for (size_t a = 0; a < at.size(); a++) {
            Row& r = rows[at[a]];
            r.shown.clear();
            if (r.items.empty()) continue;
            int best = 0;
            for (int k = 1; k < (int)r.items.size(); k++) if (r.items[k].worth > r.items[best].worth) best = k;
            if (!boxes.empty()) {
                r.shown = {best};
                place(at[a], kLast);
                for (int b = 0; b < (int)boxes.size(); b++) if (!hitsBox(r, boxes[b], gap)) avoid[a].push_back(b);
                r.shown.clear();
            }
            for (int k = 0; k < (int)r.items.size(); k++) r.shown.push_back(k);
        }
        auto clashing = [&](int s) {   // the rows of this line that something is wrong with
            std::vector<int> bad;
            for (size_t a = 0; a < at.size(); a++) {
                const Row& r = rows[at[a]];
                if (r.shown.empty()) continue;
                bool wrong = offScreen(r);
                for (int b : avoid[a]) wrong = wrong || hitsBox(r, boxes[b], s == 0 ? 0.0f : gap);
                for (int o : at)
                    wrong = wrong || (o != at[a] && !rows[o].shown.empty() && sameLine(at[a], o) && hitsRow(r, rows[o]));
                if (wrong) bad.push_back(at[a]);
            }
            return bad;
        };
        auto settle = [&]() {   // the largest step at which all is well; else what still is not
            std::vector<int> bad;
            for (int s = 0; s <= kLast; s++) {
                for (int i : at) place(i, s);
                bad = clashing(s);
                if (bad.empty()) break;
            }
            return bad;
        };
        std::vector<std::pair<int, int>> gone;   // row, item
        bool lone = false;
        for (;;) {
            std::vector<int> bad = settle();
            if (bad.empty()) break;
            int row = bad[0], item = 0, count = 0;
            bool found = false;
            for (int i : bad)
                for (int k = 0; k < (int)rows[i].shown.size(); k++, count++)
                    if (!found || rows[i].items[rows[i].shown[k]].worth <= rows[row].items[rows[row].shown[item]].worth) {
                        row = i; item = k; found = true;
                    }
            if (count == 1) {   // nothing else to leave out: smaller still, rather than nothing
                for (int s = kLast + 1; s < kNumSteps && !bad.empty(); s++) {
                    place(row, s);
                    bad = clashing(s);
                }
                if (bad.empty()) { lone = true; break; }
            }
            gone.push_back({row, rows[row].shown[item]});
            rows[row].shown.erase(rows[row].shown.begin() + item);
        }
        // A short prompt may have gone before a long one that made the room: back with what fits now, the
        // most worth first (the last to go).
        if (lone || gone.size() < 2) continue;
        for (size_t i = gone.size(); i-- > 0;) {
            std::vector<int>& shown = rows[gone[i].first].shown;
            shown.insert(std::lower_bound(shown.begin(), shown.end(), gone[i].second), gone[i].second);
            if (!settle().empty()) shown.erase(std::find(shown.begin(), shown.end(), gone[i].second));
        }
        settle();
    }
}

// Button hints centred on fixed slots along one line (the XMB dialogs' Enter / Cancel / Search).
// centre[i] and width[i] in, left to right. While neighbours keep gap between them and all stay in lo..hi
// nothing moves. Else they stand side by side with even gaps around the slots' middle, and shrink together
// if even that is too wide: returns the size to draw them at (1 as a rule); centre holds the new places.
inline float fitSlots(std::vector<float>& centre, const std::vector<float>& width, float gap, float lo, float hi) {
    const size_t n = std::min(centre.size(), width.size());
    if (n == 0 || hi <= lo) return 1.0f;
    bool ok = centre[0] - width[0] * 0.5f >= lo && centre[n - 1] + width[n - 1] * 0.5f <= hi;
    float sum = width[0];
    for (size_t i = 1; i < n; i++) {
        ok = ok && centre[i] - width[i] * 0.5f - (centre[i - 1] + width[i - 1] * 0.5f) >= gap;
        sum += width[i];
    }
    if (ok) return 1.0f;
    const float gaps = (float)(n - 1);
    const float k = std::min(1.0f, (hi - lo) / (sum + gap * gaps));
    const float g = std::min(gap * 4.0f, gaps > 0.0f ? (hi - lo - sum * k) / gaps : 0.0f);
    const float total = sum * k + g * gaps;
    float x = std::max(lo, std::min((centre[0] + centre[n - 1]) * 0.5f - total * 0.5f, hi - total));
    for (size_t i = 0; i < n; i++) {
        centre[i] = x + width[i] * k * 0.5f;
        x += width[i] * k + g;
    }
    return k;
}

}  // namespace nanohelprow
}  // namespace android
