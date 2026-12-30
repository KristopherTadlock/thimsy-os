/*
 * Copyright (C) 2026 GammaOS
 *
 * Rendering for the hierarchical settings browser. Draws a full-screen
 * modal with breadcrumbs, scrollable item list, and value indicators
 * for each setting type.
 */

#define LOG_TAG "GammaOSNano"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <log/log.h>
#include <GLES2/gl2.h>
#include <utils/SystemClock.h>   // uptimeMillis(): External Controllers' notice line

#include "NanoMenu.h"
#include "NanoMenuSettingsTree.h"
#include "NanoMenuShaders.h"
#include "NanoI18n.h"
#include "NanoRowFit.h"    // rowfit::shrink: a hint line no wider than the screen
#include "NanoSettingRows.h"   // a toggle's on value (CU-W40-C8-1)

namespace android {

void NanoMenu::renderSettingsTree() {
    // Gamepad > External Controllers: its rows again if the builder ran again (extPadsTick, run every
    // frame by render(), does the list, the lights and the answers), before the rows are drawn.
    settingsExtPadsTick();
    const bool padPage = settingsExtPadsShown() != 0;

    float sf = fminf((float)mWidth / 1080.0f, (float)mHeight / 720.0f);
    if (sf < 0.5f) sf = 0.5f;

    drawQuad(0, 0, mWidth, mHeight, 0.05f, 0.05f, 0.08f, 0.92f);

    float pad = 24.0f * sf;
    float titleScale = 2.4f * sf;
    float breadcrumbScale = 1.4f * sf;
    float rowScale = 1.9f * sf;
    float valueScale = 1.5f * sf;
    float footScale = 1.3f * sf;

    std::string breadcrumb = settingsTreeBreadcrumb();
    // A trail wider than the screen (Gamepad > External Controllers > a controller's long name, which
    // on the Player Number page is the only thing that says which controller it is for) drops its
    // leading levels for "... > " so its last level shows; a last level still too wide is cut at a
    // UTF-8 boundary with "...".
    const float crumbW = (float)mWidth - 2.0f * pad;
    if (measureText(breadcrumb.c_str(), titleScale) > crumbW) {
        std::string lead, tail = breadcrumb;
        for (size_t sep; (sep = tail.find(" > ")) != std::string::npos; ) {
            tail.erase(0, sep + 3);
            lead = "... > ";
            breadcrumb = lead + tail;
            if (measureText(breadcrumb.c_str(), titleScale) <= crumbW) break;
        }
        while (!tail.empty() && measureText(breadcrumb.c_str(), titleScale) > crumbW) {
            size_t cut = tail.size() - 1;
            while (cut > 0 && ((unsigned char)tail[cut] & 0xC0) == 0x80) cut--;   // UTF-8 boundary
            tail.erase(cut);
            breadcrumb = lead + tail + "...";
        }
    }
    drawText(breadcrumb.c_str(), pad, pad, titleScale,
             0.90f, 0.90f, 1.0f, 1.0f);

    float headerH = pad + FONT_CHAR_H * titleScale + 8.0f * sf;

    if (mSettingsNavStack.size() > 1) {
        float bY = headerH;
        const char* parentLabel = trDyn("< Back");
        drawText(parentLabel, pad, bY, breadcrumbScale,
                 0.50f, 0.50f, 0.55f, 0.7f);
        headerH = bY + FONT_CHAR_H * breadcrumbScale + 6.0f * sf;
    }

    float listTop = headerH + 4.0f * sf;
    float rowH = FONT_CHAR_H * rowScale + 12.0f * sf;
    // External Controllers keeps two lines above the footer: the Y prompt and the notice.
    const float hintH = FONT_CHAR_H * footScale + 6.0f * sf;
    const float bottomMargin = 50.0f * sf + (padPage ? 2.0f * hintH : 0.0f);
    int visibleRows = (int)((mHeight - listTop - bottomMargin) / rowH);
    if (visibleRows < 3) visibleRows = 3;

    int numItems = (int)mSettingsTreeVisible.size();

    if (numItems == 0) {
        drawText(trDyn("No items"), pad, listTop, rowScale,
                 0.5f, 0.5f, 0.55f, 0.7f);
    } else {
        if (mSettingsTreeSelected < mSettingsTreeScrollTop)
            mSettingsTreeScrollTop = mSettingsTreeSelected;
        if (mSettingsTreeSelected >= mSettingsTreeScrollTop + visibleRows)
            mSettingsTreeScrollTop = mSettingsTreeSelected - visibleRows + 1;
        if (mSettingsTreeScrollTop < 0) mSettingsTreeScrollTop = 0;

        int end = mSettingsTreeScrollTop + visibleRows;
        if (end > numItems) end = numItems;

        float ar, ag, ab; minimaAccent(ar, ag, ab);   // the highlight, in the menus' own red or the chosen Colour
        for (int i = mSettingsTreeScrollTop; i < end; i++) {
            float y = listTop + (float)(i - mSettingsTreeScrollTop) * rowH;
            bool sel = (i == mSettingsTreeSelected);

            int nodeIdx = mSettingsTreeVisible[i];
            if (nodeIdx < 0 || nodeIdx >= (int)mSettingsNodes.size()) continue;
            const auto& node = mSettingsNodes[nodeIdx];

            if (sel) {
                drawQuad(pad - 6.0f * sf, y - 2.0f * sf,
                         mWidth - pad * 2.0f + 12.0f * sf,
                         rowH - 4.0f * sf,
                         ar, ag, ab, 0.60f);
            }

            float textX = pad + 8.0f * sf;
            float textY = y + rowH * 0.15f;
            if (padPage) {
                // The row light (section 10.2): a dot in a column every row of the page keeps (empty
                // when unlit, so names never shift) and, off the cursor row, a tint at half the
                // cursor's strength; both fade out with the light. It never moves the cursor.
                const float dot = FONT_CHAR_H * rowScale * 0.45f;
                const float lit = node.lightId != -1 && !mExtPadLights.until.empty()
                                      ? extPadLightAlphaFor(node.lightId, node.arg) : 0.0f;
                if (lit > 0.0f) {
                    if (!sel)
                        drawQuad(pad - 6.0f * sf, y - 2.0f * sf, mWidth - pad * 2.0f + 12.0f * sf,
                                 rowH - 4.0f * sf, ar, ag, ab, 0.30f * lit);
                    drawRoundedRect(textX, y + (rowH - dot) * 0.5f - 2.0f * sf, dot, dot, dot * 0.5f,
                                    1.0f, 0.85f, 0.30f, lit);
                }
                textX += dot * 2.0f;
            }
            float labelR = sel ? 1.0f : 0.85f;
            float labelG = sel ? 1.0f : 0.85f;
            float labelB = sel ? 1.0f : 0.88f;
            float labelA = (node.type == SettingNodeType::kInfo) ? 0.65f : 1.0f;

            // A controller's own name is not a text of Nano's: shown as it is.
            const bool named = node.type == SettingNodeType::kExtPad;
            drawText(named ? node.label.c_str() : trDyn(node.label.c_str()), textX, textY, rowScale,
                     labelR, labelG, labelB, labelA);

            float rightEdge = mWidth - pad - 4.0f * sf;

            if (!settingsValueKnown(nodeIdx)) {   // still being read: not its default, which can be wrong
                drawText("...", rightEdge - measureText("...", valueScale), y + rowH * 0.22f, valueScale,
                         0.55f, 0.55f, 0.60f, 0.90f);
                continue;
            }

            switch (node.type) {
            case SettingNodeType::kCategory:
            case SettingNodeType::kScreen: {
                const char* arrow = ">";
                float aw = measureText(arrow, rowScale);
                drawText(arrow, rightEdge - aw, textY, rowScale,
                         0.6f, 0.6f, 0.65f, 0.8f);
                break;
            }
            case SettingNodeType::kToggle: {
                std::string val = getSettingsCachedValue(nodeIdx);
                bool isOn = settingrows::toggleIsOn(node.key, val);   // CU-W40-C8-1
                std::string pillStr = std::string("[ ") + (isOn ? trDyn("On") : trDyn("Off")) + " ]";
                const char* pill = pillStr.c_str();
                float pScale = rowScale * 0.85f;
                float pw = measureText(pill, pScale);
                drawText(pill, rightEdge - pw, y + rowH * 0.18f,
                         pScale,
                         isOn ? 0.35f : 0.80f,
                         isOn ? 0.90f : 0.40f,
                         isOn ? 0.35f : 0.40f, 1.0f);
                break;
            }
            case SettingNodeType::kText:
            case SettingNodeType::kInfo:
            case SettingNodeType::kExtPadSet: {
                // A row that carries its value (External Controllers' made rows) shows it, or nothing.
                std::string val = node.ownValue ? node.value : getSettingsCachedValue(nodeIdx);
                if (val.empty() && node.ownValue) break;
                if (val.empty()) val = "-";
                if (val.size() > 30) val = val.substr(0, 27) + "...";
                float vw = measureText(val.c_str(), valueScale);
                float maxValW = mWidth * 0.40f;
                if (vw > maxValW) {
                    while (val.size() > 4 && measureText(val.c_str(), valueScale) > maxValW) {
                        val = val.substr(0, val.size() - 4) + "...";
                    }
                    vw = measureText(val.c_str(), valueScale);
                }
                float valR = (node.type == SettingNodeType::kInfo) ? 0.55f : 0.85f;
                float valG = (node.type == SettingNodeType::kInfo) ? 0.55f : 0.85f;
                float valB = (node.type == SettingNodeType::kInfo) ? 0.60f : 0.50f;
                drawText(val.c_str(), rightEdge - vw, y + rowH * 0.22f,
                         valueScale, valR, valG, valB, 0.90f);
                break;
            }
            case SettingNodeType::kList: {
                std::string val = getSettingsCachedValue(nodeIdx);
                auto opts = parseListOptions(settingsListOptions(node));   // CU-W40-C8-3
                std::vector<std::string> values;
                for (const auto& o : opts) values.push_back(o.value);
                const int at = settingrows::choiceIndex(values, val);   // "1.30" is the choice 1.3
                std::string display = at >= 0 ? trDyn(opts[(size_t)at].label.c_str()) : val.c_str();
                if (display.size() > 25) {
                    size_t cut = 22;
                    while (cut > 0 && ((unsigned char)display[cut] & 0xC0) == 0x80) cut--;   // UTF-8 boundary
                    display = display.substr(0, cut) + "...";
                }
                std::string listStr = "< " + display + " >";
                float lw = measureText(listStr.c_str(), valueScale);
                drawText(listStr.c_str(), rightEdge - lw, y + rowH * 0.22f,
                         valueScale, 0.85f, 0.85f, 0.50f, 0.90f);
                break;
            }
            case SettingNodeType::kAction: {
                const char* arrow = ">";
                float aw = measureText(arrow, rowScale);
                drawText(arrow, rightEdge - aw, textY, rowScale,
                         0.90f, 0.55f, 0.35f, 0.8f);
                if (node.source == SettingSource::kNone) break;
                // An action on a stored value (Debugging Password) shows it before the arrow.
                const std::string val = getSettingsCachedValue(nodeIdx);
                for (const auto& o : parseListOptions(node.options)) {
                    if (o.value != val) continue;
                    const char* shown = trDyn(o.label.c_str());
                    drawText(shown, rightEdge - aw - 12.0f * sf - measureText(shown, valueScale),
                             y + rowH * 0.22f, valueScale, 0.85f, 0.85f, 0.50f, 0.90f);
                    break;
                }
                break;
            }
            case SettingNodeType::kExtPad: {
                // An attached controller: its "Player N" (or "Waiting"), then the arrow to its Player
                // Number page.
                const char* arrow = ">";
                float aw = measureText(arrow, rowScale);
                drawText(arrow, rightEdge - aw, textY, rowScale,
                         0.6f, 0.6f, 0.65f, 0.8f);
                float vw = measureText(node.value.c_str(), valueScale);
                drawText(node.value.c_str(), rightEdge - aw - 12.0f * sf - vw, y + rowH * 0.22f,
                         valueScale, 0.85f, 0.85f, 0.50f, 0.90f);
                break;
            }
            }
        }

        if (numItems > visibleRows) {
            float scrollBarH = mHeight - listTop - bottomMargin;
            float thumbH = scrollBarH * ((float)visibleRows / (float)numItems);
            if (thumbH < 10.0f * sf) thumbH = 10.0f * sf;
            float scrollRange = scrollBarH - thumbH;
            float thumbY = listTop + scrollRange *
                ((float)mSettingsTreeScrollTop / (float)(numItems - visibleRows));
            float barX = mWidth - 6.0f * sf;
            drawQuad(barX, listTop, 4.0f * sf, scrollBarH,
                     0.2f, 0.2f, 0.25f, 0.3f);
            drawQuad(barX, thumbY, 4.0f * sf, thumbH,
                     0.5f, 0.5f, 0.6f, 0.6f);
        }
    }

    std::string footer = themeButtonText(trDyn("Cross: Select | Circle: Back | L/R: Adjust"));
    footScale *= rowfit::shrinkLine(mWidth, measureText(footer.c_str(), footScale));
    float fw = measureText(footer.c_str(), footScale);
    const float footY = mHeight - FONT_CHAR_H * footScale - 10.0f * sf;
    drawText(footer.c_str(), (mWidth - fw) / 2.0f, footY,
             footScale, 0.50f, 0.50f, 0.55f, 0.85f);
    if (padPage) {
        // Y (Vibrate) only where it acts (the screens' one rule), as the PS3 themes' Y prompt; and
        // the one-line answer of a Y that did not buzz (no motor, no answer, controller gone).
        if (const char* ya = settingsExtPadYAction()) {
            const std::string prompt = themeButtonText("Square") + ": " + trDyn(ya);
            const float pw = measureText(prompt.c_str(), footScale);
            drawText(prompt.c_str(), (mWidth - pw) / 2.0f, footY - hintH,
                     footScale, 0.90f, 0.90f, 0.95f, 0.95f);
        }
        if (!mSettingsNotice.empty()) {
            if ((int64_t)android::uptimeMillis() < mSettingsNoticeUntilMs) {
                const float nw = measureText(mSettingsNotice.c_str(), footScale);
                drawText(mSettingsNotice.c_str(), (mWidth - nw) / 2.0f, footY - 2.0f * hintH,
                         footScale, 1.0f, 0.80f, 0.35f, 0.95f);
                mDisplayDirty = true;   // until it times out
            } else {
                mSettingsNotice.clear();
            }
        }
    }

    // OSK (with its inline preview line) is drawn last in render() by renderOsk().
    if (mSettingsConfirm.isOpen()) renderSettingsConfirm(sf);
}

// The question over the page (settingsConfirmKey): what will happen, then No and Yes, the chosen one
// on the page's own cursor bar.
void NanoMenu::renderSettingsConfirm(float sf) {
    const float titleScale = 1.9f * sf, textScale = 1.5f * sf, inner = 24.0f * sf;
    const float titleH = FONT_CHAR_H * titleScale + 6.0f * sf;
    const float lineH = FONT_CHAR_H * textScale + 6.0f * sf;
    const float answerH = FONT_CHAR_H * titleScale + 12.0f * sf;
    const float boxW = fminf((float)mWidth - 48.0f * sf, 760.0f * sf), textW = boxW - 2.0f * inner;
    const std::vector<std::string> title = wrapTextToWidth(trDyn("Factory Reset"), titleScale, textW);
    const std::vector<std::string> body = wrapTextToWidth(
        trDyn("Resets this system to its default settings. All apps, saves and settings on internal storage are erased."),
        textScale, textW);
    const float boxH = 2.0f * inner + (float)title.size() * titleH + (float)body.size() * lineH + inner + answerH;
    const float boxX = ((float)mWidth - boxW) / 2.0f, boxY = fmaxf(0.0f, ((float)mHeight - boxH) / 2.0f);
    drawQuad(0, 0, mWidth, mHeight, 0.0f, 0.0f, 0.0f, 0.70f);
    drawQuad(boxX, boxY, boxW, boxH, 0.10f, 0.10f, 0.15f, 1.0f);
    float y = boxY + inner;
    for (const std::string& line : title) {
        drawText(line.c_str(), boxX + inner, y, titleScale, 0.90f, 0.90f, 1.0f, 1.0f);
        y += titleH;
    }
    for (const std::string& line : body) {
        drawText(line.c_str(), boxX + inner, y, textScale, 0.85f, 0.85f, 0.88f, 1.0f);
        y += lineH;
    }
    y += inner;
    const bool yes = mSettingsConfirm.selection() == nanoconfirm::Choice::Yes;
    float ar, ag, ab; minimaAccent(ar, ag, ab);   // the highlight, in the menus' own red or the chosen Colour
    for (int i = 0; i < 2; i++) {
        const bool sel = (i == 1) == yes;
        const char* answer = i == 1 ? trDyn("Yes") : trDyn("No");
        const float x = boxX + inner + (float)i * textW / 2.0f;
        if (sel) drawQuad(x, y, textW / 2.0f, answerH, ar, ag, ab, 1.0f);
        const float c = sel ? 1.0f : 0.60f;
        drawText(answer, x + (textW / 2.0f - measureText(answer, titleScale)) / 2.0f, y + 6.0f * sf, titleScale,
                 c, c, c, 1.0f);
    }
}

} // namespace android
