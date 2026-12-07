#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_settings_pages.h"

#include "ai/openai_compatible_url.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Window.h"

#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <regex>

// partials/input.html + modules/input.ts (+ the input parts of config-sync.ts, shared.ts,
// credential-test.ts) and styles/modules/input.css.
namespace native_settings
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr float kUnbounded = 100000.0f;

bool HitSelf(msimeui::Window *window, const msimeui::Visual &visual, const POINT &point)
{
    return window && visual.HitTest(window->ClientPixelsToDips(point));
}

// ---------------------------------------------------------------------------------
// One-shot / repeating timers on the window thread (TIMERPROC, so the window's own
// WM_TIMER handling is not involved).
// ---------------------------------------------------------------------------------
class PageTimers
{
  public:
    static UINT_PTR Start(HWND hwnd, UINT ms, bool repeat, std::function<void()> callback)
    {
        const UINT_PTR id = next_++;
        entries_[id] = {hwnd, repeat, std::move(callback)};
        SetTimer(hwnd, id, ms, &PageTimers::Proc);
        return id;
    }

    static void Stop(UINT_PTR &id)
    {
        if (id == 0)
            return;
        auto it = entries_.find(id);
        if (it != entries_.end())
        {
            KillTimer(it->second.hwnd, id);
            entries_.erase(it);
        }
        id = 0;
    }

  private:
    struct Entry
    {
        HWND hwnd;
        bool repeat;
        std::function<void()> callback;
    };

    static void CALLBACK Proc(HWND hwnd, UINT, UINT_PTR id, DWORD)
    {
        auto it = entries_.find(id);
        if (it == entries_.end())
        {
            KillTimer(hwnd, id);
            return;
        }
        std::function<void()> callback = it->second.callback;
        if (!it->second.repeat)
        {
            KillTimer(hwnd, id);
            entries_.erase(it);
        }
        callback();
    }

    static inline UINT_PTR next_ = 0x7100;
    static inline std::map<UINT_PTR, Entry> entries_;
};

// ---------------------------------------------------------------------------------
// Inline text with differently styled runs: `<code>` in descriptions, the model name
// with its meta span and the 浏览器下载 link.
// ---------------------------------------------------------------------------------
struct Span
{
    std::wstring text;
    float size = kFontCaption;
    std::function<D2D1_COLOR_F()> color;
    std::wstring family;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    std::function<void()> onClick;
    float marginLeft = 0.0f;
};

class RichText : public msimeui::Visual
{
  public:
    RichText(float baseSize, float lineHeight, DWRITE_WORD_WRAPPING wrapping)
        : baseSize_(baseSize), lineHeight_(lineHeight), wrapping_(wrapping)
    {
    }

    void SetSpans(std::vector<Span> spans)
    {
        spans_ = std::move(spans);
        layout_.Reset();
        InvalidateMeasure();
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        IDWriteTextLayout *layout = Layout(availableSize.width);
        if (!layout)
            return {};
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        return {std::min(std::ceil(metrics.widthIncludingTrailingWhitespace), availableSize.width), metrics.height};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        ID2D1RenderTarget *target = dr.GetRenderTarget();
        IDWriteTextLayout *layout = Layout(bounds_.width);
        if (!target || !layout)
            return;
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const UINT32 length = static_cast<UINT32>(Text(i).size());
            const D2D1_COLOR_F color = spans_[i].color ? spans_[i].color() : CurrentPalette().text;
            if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color))
                layout->SetDrawingEffect(brush, {start, length});
            layout->SetUnderline(static_cast<int>(i) == hovered_ && spans_[i].onClick, {start, length});
            start += length;
        }
        if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(CurrentPalette().text))
            target->DrawTextLayout(D2D1::Point2F(bounds_.x, bounds_.y), layout, brush,
                                   D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }

    bool OnMouseMove(const POINT &point, WPARAM) override
    {
        const int span = SpanAt(point);
        if (span != hovered_)
        {
            hovered_ = span;
            InvalidateVisual();
        }
        return false;
    }

    void OnMouseLeave() override
    {
        if (hovered_ >= 0)
        {
            hovered_ = -1;
            InvalidateVisual();
        }
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = SpanAt(point);
        return pressed_ >= 0 && spans_[pressed_].onClick;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        const int span = SpanAt(point);
        const bool clicked = span >= 0 && span == pressed_ && spans_[span].onClick;
        pressed_ = -1;
        if (clicked)
            spans_[span].onClick();
        return clicked;
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, hovered_ >= 0 && spans_[hovered_].onClick ? IDC_HAND : IDC_ARROW);
    }

  private:
    // A margin-left becomes leading spaces' worth of advance via a narrow no-break space run.
    std::wstring Text(size_t i) const
    {
        return spans_[i].text;
    }

    int SpanAt(const POINT &point)
    {
        if (!window_ || !layout_)
            return -1;
        const PointF dip = window_->ClientPixelsToDips(point);
        BOOL trailing = FALSE;
        BOOL inside = FALSE;
        DWRITE_HIT_TEST_METRICS metrics{};
        layout_->HitTestPoint(dip.x - bounds_.x, dip.y - bounds_.y, &trailing, &inside, &metrics);
        if (!inside)
            return -1;
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const UINT32 length = static_cast<UINT32>(Text(i).size());
            if (metrics.textPosition >= start && metrics.textPosition < start + length)
                return static_cast<int>(i);
            start += length;
        }
        return -1;
    }

    IDWriteTextLayout *Layout(float maxWidth)
    {
        const float width = wrapping_ == DWRITE_WORD_WRAPPING_NO_WRAP ? kUnbounded : std::max(maxWidth, 1.0f);
        if (layout_ && width_ == width)
            return layout_.Get();
        layout_.Reset();
        width_ = width;
        IDWriteFactory *factory = DWriteFactory();
        if (!factory)
            return nullptr;
        std::wstring text;
        for (size_t i = 0; i < spans_.size(); ++i)
            text += Text(i);
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(factory->CreateTextFormat(UiFontFamily().c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, baseSize_, L"zh-cn",
                                             format.GetAddressOf())))
            return nullptr;
        msimeui::ApplyUiFontFallback(factory, format.Get());
        if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), width,
                                             kUnbounded, layout_.GetAddressOf())))
            return nullptr;
        layout_->SetWordWrapping(wrapping_);
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const DWRITE_TEXT_RANGE range = {start, static_cast<UINT32>(Text(i).size())};
            layout_->SetFontSize(spans_[i].size, range);
            layout_->SetFontWeight(spans_[i].weight, range);
            if (!spans_[i].family.empty())
                layout_->SetFontFamilyName(spans_[i].family.c_str(), range);
            start += range.length;
        }
        if (lineHeight_ > 0.0f)
        {
            DWRITE_LINE_METRICS line{};
            UINT32 count = 0;
            layout_->GetLineMetrics(&line, 1, &count);
            if (count > 0)
            {
                const float spacing = baseSize_ * lineHeight_;
                layout_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, spacing,
                                        line.baseline + (spacing - line.height) * 0.5f);
            }
        }
        return layout_.Get();
    }

    float baseSize_ = kFontCaption;
    float lineHeight_ = 0.0f;
    DWRITE_WORD_WRAPPING wrapping_ = DWRITE_WORD_WRAPPING_WRAP;
    std::vector<Span> spans_;
    float width_ = -1.0f;
    ComPtr<IDWriteTextLayout> layout_;
    int hovered_ = -1;
    int pressed_ = -1;
};

std::function<D2D1_COLOR_F()> Muted()
{
    return [] { return CurrentPalette().textMuted; };
}

// `<code>` inside a 12px description: the default monospace font for zh-CN pages
// (NSimSun) at the inherited 12px.
Span Code(std::wstring text)
{
    Span span{std::move(text), kFontCaption, Muted(), L"NSimSun"};
    return span;
}

Span Plain(std::wstring text)
{
    return Span{std::move(text), kFontCaption, Muted()};
}

// ---------------------------------------------------------------------------------
// Small layout helpers
// ---------------------------------------------------------------------------------

// `.section-item-row`: padding 12px 0 with a 1px divider on top.
class ItemRow : public msimeui::Container
{
  public:
    ItemRow(VisualPtr child, bool last) : msimeui::Container(std::move(child)), last_(last)
    {
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        padding_ = {0.0f, 12.0f + CssBorder(), 0.0f, last_ ? 0.0f : 12.0f};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().divider);
        msimeui::Container::Render(dr);
    }

  private:
    bool last_ = false;
};

// border-top separated block (`.word-to-character-keys-row`: padding-top 16px).
class TopRuled : public msimeui::Container
{
  public:
    TopRuled(VisualPtr child, float paddingTop) : msimeui::Container(std::move(child)), paddingTop_(paddingTop)
    {
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        padding_ = {0.0f, paddingTop_ + CssBorder(), 0.0f, 0.0f};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().divider);
        msimeui::Container::Render(dr);
    }

  private:
    float paddingTop_ = 0.0f;
};

// Plain padded box.
VisualPtr Padded(VisualPtr child, Thickness padding)
{
    auto box = std::make_shared<msimeui::Container>(std::move(child));
    box->SetPadding(padding);
    return box;
}

// `opacity` without blocking input.
class OpacityBox : public msimeui::Container
{
  public:
    explicit OpacityBox(VisualPtr child) : msimeui::Container(std::move(child))
    {
    }

    void SetDimmed(bool dimmed)
    {
        if (dimmed_ == dimmed)
            return;
        dimmed_ = dimmed;
        InvalidateVisual();
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (!dimmed_)
        {
            msimeui::Container::Render(dr);
            return;
        }
        PushOpacity(dr, 0.45f);
        msimeui::Container::Render(dr);
        PopOpacity(dr);
    }

  private:
    bool dimmed_ = false;
};

// Title (+ description) where the title is a sub item (`.section-item-row .section-title`).
VisualPtr SubBlock(std::wstring title, std::wstring description, bool descriptionMargin = true)
{
    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeSubTitle(std::move(title)));
    if (!description.empty())
    {
        auto desc = MakeDescription(std::move(description));
        if (!descriptionMargin)
            desc->SetMargin({0.0f, 0.0f, 0.0f, 0.0f});
        column->Add(desc);
    }
    return column;
}

std::shared_ptr<Label> Description(std::wstring text, float marginTop = 4.0f)
{
    auto label = MakeDescription(std::move(text));
    label->SetMargin({0.0f, marginTop, 0.0f, 0.0f});
    return label;
}

// Ghost button (transparent, muted 12px text, 30px tall, 6px radius).
class GhostButton : public msimeui::Visual
{
  public:
    explicit GhostButton(std::wstring text) : text_(std::move(text))
    {
        SetMargin({0.0f, 2.0f, 0.0f, 0.0f});
    }

    void SetOnClick(std::function<void()> handler)
    {
        onClick_ = std::move(handler);
    }

    SizeF Measure(const SizeF &) override
    {
        return {MeasureTextWidth(text_, Style()) + 20.0f + CssBorder() * 2.0f, 30.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        if (hovered_)
            FillRounded(dr, bounds_, 6.0f, p.buttonSecondaryBg);
        StrokeRounded(dr, bounds_, 6.0f, p.border, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, hovered_ ? p.text : p.textMuted, true);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = HitSelf(window_, *this, point);
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (HitSelf(window_, *this, point) && onClick_)
            onClick_();
        return true;
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        InvalidateVisual();
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, IDC_HAND);
    }

  private:
    static TextStyle Style()
    {
        TextStyle style;
        style.size = kFontCaption;
        return style;
    }

    std::wstring text_;
    bool hovered_ = false;
    bool pressed_ = false;
    std::function<void()> onClick_;
};

// `.credential-test-button`: 12px system font, line-height 1.4, padding 4px 10px, 5px radius.
class TestButton : public msimeui::Visual
{
  public:
    explicit TestButton(std::wstring text) : idle_(text), text_(std::move(text))
    {
    }

    void SetOnClick(std::function<void()> handler)
    {
        onClick_ = std::move(handler);
    }

    void SetBusy(bool busy)
    {
        busy_ = busy;
        text_ = busy ? L"测试中…" : idle_;
        InvalidateMeasure();
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &) override
    {
        const float width = std::max(64.0f, MeasureTextWidth(text_, Style()) + 20.0f + CssBorder() * 2.0f);
        return {width, kFontCaption * 1.4f + 8.0f + CssBorder() * 2.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        if (busy_)
            PushOpacity(dr, 0.65f);
        FillRounded(dr, bounds_, 5.0f, hovered_ && !busy_ ? p.buttonSecondaryHover : p.buttonSecondaryBg);
        StrokeRounded(dr, bounds_, 5.0f, p.controlBorder, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, p.buttonSecondaryText, true);
        if (busy_)
            PopOpacity(dr);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = !busy_ && HitSelf(window_, *this, point);
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (HitSelf(window_, *this, point) && onClick_)
            onClick_();
        return true;
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        InvalidateVisual();
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, busy_ ? IDC_WAIT : IDC_HAND);
    }

  private:
    static TextStyle Style()
    {
        TextStyle style = ControlStyle();
        style.size = kFontCaption;
        style.lineHeight = 1.4f;
        return style;
    }

    std::wstring idle_;
    std::wstring text_;
    bool busy_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
    std::function<void()> onClick_;
};

// ---------------------------------------------------------------------------------
// `.translation-api-field`: label over a Consolas input on --surface-sunken, with the
// eye toggle for secrets.
// ---------------------------------------------------------------------------------
const char *kEyeShow =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" )"
    R"(stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">)"
    R"(<path d="M2.5 12s3.5-6 9.5-6 9.5 6 9.5 6-3.5 6-9.5 6-9.5-6-9.5-6Z"/><circle cx="12" cy="12" r="2.6"/></svg>)";
const char *kEyeHide =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" )"
    R"(stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">)"
    R"(<path d="m3 3 18 18"/><path d="M10.6 6.1A9.6 9.6 0 0 1 12 6c6 0 9.5 6 9.5 6a16 16 0 0 1-2.2 3"/>)"
    R"(<path d="M6.2 6.3C3.8 8.1 2.5 12 2.5 12s3.5 6 9.5 6a9 9 0 0 0 3-.5"/></svg>)";

class ApiField : public msimeui::Panel
{
  public:
    ApiField(std::wstring label, std::wstring placeholder, bool password, bool readOnly)
        : password_(password), readOnly_(readOnly), placeholder_(placeholder)
    {
        TextStyle labelStyle;
        labelStyle.size = kFontCaption;
        labelStyle.weight = DWRITE_FONT_WEIGHT_MEDIUM;
        label_ = std::make_shared<Label>(std::move(label), labelStyle, TextRole::Secondary);
        AddChild(label_);
        if (!readOnly_)
        {
            box_ = std::make_shared<msimeui::TextBox>(InputHeight(), placeholder);
            box_->SetChromeVisible(false);
            box_->SetPasswordMode(password_);
            box_->SetFontSize(13.0f);
            box_->SetPlaceholderFontSize(13.0f);
            box_->SetOnFocusChanged([this](bool focused) {
                if (!focused)
                    Commit();
                InvalidateVisual();
            });
            box_->SetOnSubmit([this]() { Commit(); });
            AddChild(box_);
        }
    }

    void SetText(const std::wstring &text)
    {
        if (box_ && box_->IsFocused())
            return;
        value_ = text;
        committed_ = text;
        if (box_)
            box_->SetText(text);
        InvalidateVisual();
    }

    // What the input holds: the live text while editing, else the last set/committed value
    // (the box only takes text once it is attached to the window).
    std::wstring GetText() const
    {
        return box_ && box_->IsFocused() ? box_->GetText() : value_;
    }

    void SetOnCommit(std::function<void(const std::wstring &)> handler)
    {
        onCommit_ = std::move(handler);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        ApplyAppearance();
        const SizeF label = label_->MeasureInLayout(availableSize);
        labelHeight_ = label.height;
        if (box_)
            box_->MeasureInLayout({InputWidth(availableSize.width), InputHeight()});
        return {availableSize.width, labelHeight_ + 7.0f + InputHeight()};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        label_->ArrangeInLayout({finalRect.x, finalRect.y, finalRect.width, labelHeight_});
        if (box_)
            box_->ArrangeInLayout({finalRect.x, InputRect().y, InputWidth(finalRect.width), InputHeight()});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (appliedLight_ != CurrentPalette().light)
            ApplyAppearance();
        const Palette &p = CurrentPalette();
        label_->Render(dr);
        const RectF input = InputRect();
        const bool focused = box_ && box_->IsFocused();
        if (focused)
        {
            // box-shadow: 0 0 0 2px color-mix(accent 20%)
            FillRounded(dr, Inflate(input, 2.0f), 8.0f, WithAlpha(p.accent, 0.2f));
        }
        FillRounded(dr, input, 6.0f, Over(focused ? p.controlBg : p.surfaceSunken, Over(p.cardBg, p.chromeBg)));
        StrokeRounded(dr, input, 6.0f, focused ? p.accent : p.controlBorder, 1.0f);
        if (box_)
        {
            box_->Render(dr);
        }
        else
        {
            const RectF text = {input.x + 12.0f + CssBorder(), input.y, input.width - 24.0f, input.height};
            if (value_.empty())
                DrawTextInRect(dr, placeholder_, InputStyle(), text, p.textSubtle);
            else
                DrawTextInRect(dr, value_, InputStyle(), text, p.text);
        }
        if (password_)
        {
            const RectF eye = EyeRect();
            if (eyeHot_)
                FillRounded(dr, eye, 5.0f, WithAlpha(p.text, 0.08f));
            const D2D1_COLOR_F color = eyeHot_ ? p.text : p.textMuted;
            const std::string markup = TintSvg(revealed_ ? kEyeHide : kEyeShow, color);
            DrawSvg(dr, markup, {eye.x + 7.0f, eye.y + 7.0f, 18.0f, 18.0f});
        }
    }

    msimeui::Visual *FindVisualAt(const PointF &point) override
    {
        if (!HitTest(point))
            return nullptr;
        if (password_ && Contains(EyeRect(), point))
            return this;
        if (box_ && box_->HitTest(point))
            return box_.get();
        return this;
    }

    msimeui::Visual *FindFocusableAt(const PointF &point) override
    {
        if (password_ && Contains(EyeRect(), point))
            return nullptr;
        return box_ && box_->HitTest(point) ? box_.get() : nullptr;
    }

    bool OnMouseMove(const POINT &point, WPARAM) override
    {
        const bool hot = password_ && window_ && Contains(EyeRect(), window_->ClientPixelsToDips(point));
        if (hot != eyeHot_)
        {
            eyeHot_ = hot;
            InvalidateVisual();
        }
        return true;
    }

    void OnMouseLeave() override
    {
        eyeHot_ = false;
        InvalidateVisual();
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        return password_ && window_ && Contains(EyeRect(), window_->ClientPixelsToDips(point));
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (password_ && window_ && Contains(EyeRect(), window_->ClientPixelsToDips(point)))
        {
            revealed_ = !revealed_;
            box_->SetPasswordMode(!revealed_);
            InvalidateVisual();
            return true;
        }
        return false;
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, eyeHot_ ? IDC_HAND : IDC_ARROW);
    }

  private:
    static TextStyle InputStyle()
    {
        TextStyle style;
        style.size = 13.0f;
        style.family = L"Consolas";
        return style;
    }

    static float InputHeight()
    {
        // padding 10px 12px, 13px Consolas, 1px border
        return LineHeight(InputStyle()) + 20.0f + CssBorder() * 2.0f;
    }

    // The secret input reserves 42px on the right for the eye button.
    float InputWidth(float width) const
    {
        return std::max(width - (password_ ? 30.0f : 0.0f), 0.0f);
    }

    RectF InputRect() const
    {
        return {bounds_.x, bounds_.y + labelHeight_ + 7.0f, bounds_.width, InputHeight()};
    }

    RectF EyeRect() const
    {
        const RectF input = InputRect();
        return {input.x + input.width - 5.0f - 32.0f, input.y + (input.height - 32.0f) * 0.5f, 32.0f, 32.0f};
    }

    void ApplyAppearance()
    {
        if (!box_)
            return;
        const Palette &p = CurrentPalette();
        appliedLight_ = p.light;
        msimeui::TextBox::Appearance appearance;
        appearance.cornerRadius = 6.0f;
        appearance.borderWidth = CssBorder();
        appearance.paddingX = 12.0f;
        appearance.paddingY = 10.0f;
        appearance.text = p.text;
        appearance.selection = WithAlpha(p.accent, 0.45f);
        appearance.placeholder = p.textSubtle;
        appearance.fontFamily = L"Consolas";
        box_->SetAppearance(appearance);
    }

    void Commit()
    {
        std::wstring text = box_->GetText();
        const auto first = text.find_first_not_of(L" \t\r\n");
        const auto last = text.find_last_not_of(L" \t\r\n");
        text = first == std::wstring::npos ? std::wstring() : text.substr(first, last - first + 1);
        if (text != box_->GetText())
            box_->SetText(text);
        value_ = text;
        if (text == committed_)
            return;
        committed_ = text;
        if (onCommit_)
            onCommit_(text);
    }

    bool password_ = false;
    bool readOnly_ = false;
    bool revealed_ = false;
    bool eyeHot_ = false;
    bool appliedLight_ = false;
    std::wstring placeholder_;
    std::wstring value_;
    std::wstring committed_;
    float labelHeight_ = 0.0f;
    std::shared_ptr<Label> label_;
    std::shared_ptr<msimeui::TextBox> box_;
    std::function<void(const std::wstring &)> onCommit_;
};

// `.translation-api-grid`: two columns, gap 16px; wide fields span both.
class FieldGrid : public msimeui::Panel
{
  public:
    void Add(VisualPtr field, bool wide)
    {
        wide_.push_back(wide);
        AddChild(std::move(field));
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        Place(availableSize.width, false, 0.0f, 0.0f);
        return {availableSize.width, height_};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        Place(finalRect.width, true, finalRect.x, finalRect.y);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        for (const auto &child : children_)
            child->Render(dr);
    }

  private:
    void Place(float width, bool arrange, float x0, float y0)
    {
        const float column = std::max((width - 16.0f) * 0.5f, 0.0f);
        float y = 0.0f;
        size_t i = 0;
        height_ = 0.0f;
        while (i < children_.size())
        {
            if (wide_[i])
            {
                const SizeF size = children_[i]->MeasureInLayout({width, kUnbounded});
                if (arrange)
                    children_[i]->ArrangeInLayout({x0, y0 + y, width, size.height});
                y += size.height + 16.0f;
                ++i;
                continue;
            }
            float rowHeight = 0.0f;
            size_t count = 0;
            while (i + count < children_.size() && !wide_[i + count] && count < 2)
            {
                rowHeight = std::max(rowHeight, children_[i + count]->MeasureInLayout({column, kUnbounded}).height);
                ++count;
            }
            for (size_t k = 0; k < count && arrange; ++k)
                children_[i + k]->ArrangeInLayout(
                    {x0 + static_cast<float>(k) * (column + 16.0f), y0 + y, column, rowHeight});
            y += rowHeight + 16.0f;
            i += count;
        }
        height_ = std::max(y - 16.0f, 0.0f);
    }

    std::vector<bool> wide_;
    float height_ = 0.0f;
};

// ---------------------------------------------------------------------------------
// Credential test (credential-test.ts)
// ---------------------------------------------------------------------------------
using ConfigMap = std::map<std::string, std::string>;

class CredentialTest
{
  public:
    CredentialTest(PageContext &context, std::function<std::string()> service, std::function<ConfigMap()> config,
                   std::function<ConfigMap()> snapshot)
        : context_(context), service_(std::move(service)), config_(std::move(config)), snapshot_(std::move(snapshot))
    {
        button_ = std::make_shared<TestButton>(L"测试配置");
        TextStyle style = CaptionStyle();
        style.lineHeight = 1.45f;
        style.wrap = true;
        status_ = std::make_shared<Label>(L"", style, TextRole::Muted);
        statusBox_ = std::make_shared<Hideable>(status_, false);
        auto row = std::make_shared<Row>(12.0f);
        row->Add(button_);
        row->Add(statusBox_, 1.0f);
        row->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
        row_ = row;
        std::weak_ptr<bool> alive = alive_;
        button_->SetOnClick([this, alive]() {
            if (alive.expired())
                return;
            Start();
        });
        context.OnMessage("apiCredentialTestResult", [this, alive](const Json &message) {
            if (alive.expired())
                return;
            OnResult(message);
        });
    }

    ~CredentialTest()
    {
        PageTimers::Stop(timer_);
        alive_.reset();
    }

    VisualPtr View() const
    {
        return row_;
    }

  private:
    void SetStatus(const std::wstring &text, int kind)
    {
        status_->SetText(text);
        if (kind > 0)
            status_->SetColor(Hex(0x4CAF72));
        else if (kind < 0)
            status_->SetColor(Hex(0xD96767));
        else
            status_->SetRole(TextRole::Muted);
        statusBox_->SetVisible(!text.empty());
    }

    void Finish()
    {
        PageTimers::Stop(timer_);
        requestId_.clear();
        button_->SetBusy(false);
    }

    void Start()
    {
        if (!requestId_.empty())
            return;
        requestId_ = context_.model.NewRequestId("credential");
        pendingService_ = service_();
        pendingSnapshot_ = snapshot_();
        Json config = Json::object();
        for (const auto &[key, value] : config_())
            config[key] = value;
        const std::string id = requestId_;
        std::weak_ptr<bool> alive = alive_;
        timer_ = PageTimers::Start(context_.host.Hwnd(), 30000, false, [this, alive, id]() {
            if (alive.expired() || requestId_ != id)
                return;
            timer_ = 0;
            Finish();
            SetStatus(L"测试超时，请重试", -1);
        });
        button_->SetBusy(true);
        SetStatus(L"正在连接服务，请稍候…", 0);
        context_.model.Post("apiCredentialTest",
                            Json{{"requestId", requestId_}, {"service", pendingService_}, {"config", config}});
    }

    void OnResult(const Json &message)
    {
        if (requestId_.empty() || message.value("requestId", std::string()) != requestId_)
            return;
        const bool matches = pendingService_ == service_() && pendingSnapshot_ == snapshot_();
        Finish();
        if (!matches)
        {
            SetStatus(L"配置已变更，请重新测试", 0);
            return;
        }
        SetStatus(Widen(message.value("message", std::string())), message.value("ok", false) ? 1 : -1);
    }

    PageContext &context_;
    std::function<std::string()> service_;
    std::function<ConfigMap()> config_;
    std::function<ConfigMap()> snapshot_;
    std::shared_ptr<TestButton> button_;
    std::shared_ptr<Label> status_;
    std::shared_ptr<Hideable> statusBox_;
    VisualPtr row_;
    std::string requestId_;
    std::string pendingService_;
    ConfigMap pendingSnapshot_;
    UINT_PTR timer_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// ---------------------------------------------------------------------------------
// Page state
// ---------------------------------------------------------------------------------
struct InputPage
{
    ~InputPage()
    {
        PageTimers::Stop(shuangpinRefreshTimer);
    }

    PageContext *context = nullptr;

    // Input scheme
    std::shared_ptr<RadioGroup> schemeGroup = std::make_shared<RadioGroup>();
    std::shared_ptr<Dropdown> shuangpin;
    std::shared_ptr<Label> shuangpinDirectory;
    std::shared_ptr<Hideable> shuangpinDirectoryBox;
    UINT_PTR shuangpinRefreshTimer = 0;
    bool shuangpinRefreshPending = false;

    // Word to character
    std::shared_ptr<RadioGroup> wordKeys = std::make_shared<RadioGroup>();
    std::shared_ptr<RadioOption> wordKeysBrackets;
    std::shared_ptr<RadioOption> wordKeysMinusEqual;
    std::shared_ptr<RadioGroup> punctuationLock = std::make_shared<RadioGroup>();

    // Fuzzy / smart punctuation
    std::vector<std::shared_ptr<Dimmable>> fuzzyRules;
    std::shared_ptr<Hideable> fuzzyHint;
    std::vector<std::shared_ptr<ToggleSwitch>> smartOptions;
    std::shared_ptr<Hideable> smartHint;

    // Translation
    std::shared_ptr<ToggleSwitch> translationsToggle;
    std::shared_ptr<OpacityBox> translationOptions;
    std::vector<std::shared_ptr<Dimmable>> translationInputs;
    std::shared_ptr<Dimmable> showPosBlock;
    std::shared_ptr<Dimmable> singleSenseBlock;
    std::shared_ptr<ApiField> aiSummary;
    std::shared_ptr<Label> warning;
    std::shared_ptr<Hideable> warningBox;
    std::unique_ptr<CredentialTest> credentialTest;

    std::map<std::string, std::string> AiState() const
    {
        SettingsModel &model = context->model;
        return {{"provider", model.GetString("ai_assistant.provider")},
                {"endpoint", model.GetString("ai_assistant.endpoint")},
                {"model", model.GetString("ai_assistant.model")},
                {"token", model.GetString("ai_assistant.token")}};
    }

    // isUsableAiAssistantState
    bool AiUsable() const
    {
        auto state = AiState();
        const auto trim = [](std::string text) {
            const auto first = text.find_first_not_of(" \t\r\n");
            const auto last = text.find_last_not_of(" \t\r\n");
            return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
        };
        const std::string aiProvider = trim(state["provider"]);
        const std::string t = trim(state["token"]);
        const bool placeholder = (!t.empty() && t.front() == '<' && t.back() == '>') || t.rfind("FAKESECRET_", 0) == 0;
        const std::string model = trim(state["model"]);
        const std::string rawEndpoint = trim(state["endpoint"]);
        if (aiProvider == "local")
        {
            const std::string endpoint = OpenAiCompatibleUrl::ChatCompletionsEndpoint(rawEndpoint);
            return OpenAiCompatibleUrl::IsLoopbackUrl(endpoint) && !model.empty() && (t.empty() || !placeholder);
        }
        return !t.empty() && !placeholder && !model.empty() &&
               (rawEndpoint.rfind("http://", 0) == 0 || rawEndpoint.rfind("https://", 0) == 0);
    }

    void SyncWarning()
    {
        warning->SetText(L"请先在「整句翻译」页面填写接口地址、Token 和模型");
        warningBox->SetVisible(!AiUsable());
    }

    void SyncAiView()
    {
        auto state = AiState();
        aiSummary->SetText(AiUsable() ? Widen(state["provider"] + " · " + state["model"]) : std::wstring());
        SyncWarning();
    }

    // setCandidateTranslationOptionsDisabled: the block greys out, its rows and fields stop
    // taking input (the test button keeps working), 显示词性 and 只显示单条释义 turn aria-disabled.
    void SetTranslationsEnabled(bool enabled)
    {
        translationOptions->SetDimmed(!enabled);
        for (auto &dim : translationInputs)
            dim->SetDisabled(!enabled);
        showPosBlock->SetDisabled(!enabled);
        singleSenseBlock->SetDisabled(!enabled);
    }
};

// `.content-page-option`: column, margin-top 8px, items separated by .input-option-divider.
std::shared_ptr<Column> OptionList(const std::vector<VisualPtr> &items, float marginTop = 8.0f)
{
    auto column = std::make_shared<Column>(0.0f);
    column->SetMargin({0.0f, marginTop, 0.0f, 0.0f});
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (i > 0)
            column->Add(std::make_shared<Divider>(Divider::Kind::Option));
        column->Add(items[i]);
    }
    return column;
}

std::shared_ptr<RadioOption> PaddedRadio(std::shared_ptr<RadioOption> radio)
{
    radio->SetInnerPadding({4.0f, 8.0f, 4.0f, 8.0f});
    return radio;
}

std::shared_ptr<Label> DisabledHint()
{
    TextStyle style;
    style.size = kFontCaption;
    auto label = std::make_shared<Label>(L"开启总开关后生效", style, TextRole::Muted);
    label->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
    return label;
}

// `.toggle-section-details .section-header { padding: 2px 0 }`
VisualPtr DetailsRow(std::wstring title, std::wstring description, VisualPtr control)
{
    return Padded(
        std::make_shared<SettingRow>(SubBlock(std::move(title), std::move(description), false), std::move(control)),
        {0.0f, 2.0f, 0.0f, 2.0f});
}

// `.frequency-option-row { padding: 10px 0 }`
VisualPtr FrequencyRow(VisualPtr left, VisualPtr control)
{
    return Padded(std::make_shared<SettingRow>(std::move(left), std::move(control)), {0.0f, 10.0f, 0.0f, 10.0f});
}

// `.translation-language-row { padding: 14px 0; gap: 16px }`
VisualPtr LanguageRow(std::wstring title, std::wstring description, VisualPtr control)
{
    auto left = SubBlock(std::move(title), std::move(description));
    left->SetMargin({0.0f, 0.0f, 6.0f, 0.0f});
    return Padded(std::make_shared<SettingRow>(left, std::move(control)), {0.0f, 14.0f, 0.0f, 14.0f});
}

// The expandable header (`.toggle-section-header`) with its master switch, and the details.
struct ToggleSection
{
    std::shared_ptr<Expander> expander;
    std::shared_ptr<Hideable> details;
};

ToggleSection MakeToggleSection(std::wstring title, VisualPtr detailsContent)
{
    ToggleSection section;
    section.expander = std::make_shared<Expander>(std::move(title));
    detailsContent->SetMargin({18.0f, 4.0f, 0.0f, 0.0f});
    section.details = std::make_shared<Hideable>(detailsContent, false);
    std::weak_ptr<Hideable> details = section.details;
    section.expander->SetOnToggled([details](bool expanded) {
        if (auto box = details.lock())
            box->SetVisible(expanded);
    });
    return section;
}
} // namespace

namespace
{
std::shared_ptr<Column> Col(std::initializer_list<VisualPtr> items, float gap = 0.0f)
{
    auto column = std::make_shared<Column>(gap);
    for (const auto &item : items)
        column->Add(item);
    return column;
}

std::shared_ptr<ToggleSwitch> Toggle(PageContext &context, const char *path)
{
    return BindToggle(context, path);
}

std::vector<DropdownOption> BuiltinShuangpin()
{
    return Options({{"xiaohe", L"小鹤双拼"},
                    {"ziranma", L"自然码双拼"},
                    {"shoudao", L"首道双拼"},
                    {"microsoft", L"微软双拼"},
                    {"sogou", L"搜狗双拼"},
                    {"ziguang", L"紫光双拼"},
                    {"zhinengabc", L"智能ABC"},
                    {"guobiao", L"国标双拼"},
                    {"pinyinjiajia", L"拼音加加"}});
}

VisualPtr ItemSetting(std::wstring title, std::wstring description, VisualPtr control, bool first, bool last)
{
    auto row = std::make_shared<ItemRow>(
        std::make_shared<SettingRow>(SubBlock(std::move(title), std::move(description)), std::move(control)), last);
    if (first)
        row->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
    return row;
}
} // namespace

VisualPtr BuildInputPage(PageContext &context)
{
    auto state = std::make_shared<InputPage>();
    state->context = &context;
    InputPage *s = state.get();
    SettingsModel *model = &context.model;
    HostServices *host = &context.host;
    PageBuilder page(L"输入");

    // ---- 输入方案 ----
    {
        auto quanpin = s->schemeGroup->Add(L"全拼", "quanpin");
        auto shuangpin = s->schemeGroup->Add(L"双拼", "shuangpin");
        s->schemeGroup->SetValue("quanpin");
        s->schemeGroup->SetOnChanged([model](const std::string &value) { model->Update("input.schema", value); });
        // .input-option-content: margin-top 12px, gap 8px
        auto options = Col({quanpin, std::make_shared<Divider>(Divider::Kind::Option), shuangpin}, 8.0f);
        options->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        page.AddSection(Col({MakeTitle(L"输入方案"), options}));
    }

    // ---- 双拼方案 ----
    {
        Dropdown::Options settings;
        settings.paddingLeft = 9.0f;
        settings.minWidth = 110.0f;
        settings.menuMinWidth = 110.0f;
        s->shuangpin = BindDropdown(context, "input.shuangpin_schema", BuiltinShuangpin(), settings);
        page.AddSection(MakeRow(L"双拼方案", L"", s->shuangpin));
    }

    // ---- 自定义双拼 ----
    {
        // The NSimSun runs make each line box taller than 1.6 x 12px (31 device px at 150%).
        auto description = std::make_shared<RichText>(kFontCaption, 20.67f / kFontCaption, DWRITE_WORD_WRAPPING_WRAP);
        description->SetSpans(
            {Plain(L"把 UTF-8 编码的 "), Code(L".toml"),
             Plain(L" 双拼方案文件放进下面的文件夹，点击“刷新方案”后即可在上方双拼方案中选择。 文件里用 "),
             Code(L"zero_initial_rule"), Plain(L" 选择零声母规则，在 "), Code(L"[initials]"), Plain(L" 和 "),
             Code(L"[finals]"), Plain(L" 中写声母、韵母对应的按键，完整写法见项目文档中的 "),
             Code(L"docs/custom-shuangpin.example.toml"),
             Plain(L"。 "
                   L"有错误的方案会显示为灰色，鼠标悬停可查看原因。修改正在使用的方案文件后，需要切换一次方案或重启输入"
                   L"法才会生效。")});
        description->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        s->shuangpinDirectory = std::make_shared<Label>(L"", CaptionStyle(), TextRole::Muted);
        s->shuangpinDirectory->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        s->shuangpinDirectoryBox = std::make_shared<Hideable>(s->shuangpinDirectory, false);
        auto left = Col({MakeTitle(L"自定义双拼"), description, s->shuangpinDirectoryBox});

        auto open = std::make_shared<GhostButton>(L"打开目录");
        open->SetOnClick([model]() { model->Post("openShuangpinDirectory"); });
        auto refresh = std::make_shared<GhostButton>(L"刷新方案");
        std::weak_ptr<InputPage> weakRefreshState = state;
        refresh->SetOnClick([weakRefreshState, model, host]() {
            auto locked = weakRefreshState.lock();
            if (!locked)
                return;
            // Wait for the rescanned snapshot; report a failure if it does not come back.
            PageTimers::Stop(locked->shuangpinRefreshTimer);
            locked->shuangpinRefreshPending = true;
            locked->shuangpinRefreshTimer = PageTimers::Start(host->Hwnd(), 5000, false, [weakRefreshState, host]() {
                auto pageState = weakRefreshState.lock();
                if (!pageState)
                    return;
                pageState->shuangpinRefreshTimer = 0;
                if (!pageState->shuangpinRefreshPending)
                    return;
                pageState->shuangpinRefreshPending = false;
                host->ShowToast(L"刷新失败，请稍后重试", false);
            });
            model->Post("configRequest");
        });
        auto actions = std::make_shared<Row>(8.0f);
        actions->SetAlign(Row::Align::Start);
        actions->Add(open);
        actions->Add(refresh);
        auto row = std::make_shared<Row>(16.0f);
        row->SetAlign(Row::Align::Start);
        row->Add(left, 1.0f);
        row->Add(actions);
        page.AddSection(row);
    }

    // ---- 输入纠错 ----
    page.AddSection(
        Col({MakeTitleBlock(
                 L"输入纠错",
                 L"全拼输错时按误键类型给出纠正候选，默认关闭；开启后预编辑始终显示原始输入，纠正结果仅出现在候选中"),
             ItemSetting(L"乱序纠错", L"相邻字母顺序打错时纠正，如 sahng → shang（上）",
                         Toggle(context, "quanpin.autocorrect_transposition"), true, false),
             ItemSetting(L"邻键纠错", L"误触相邻按键时纠正，如 shabg → shang（上）；默认关闭",
                         Toggle(context, "quanpin.autocorrect_neighbor"), false, false),
             ItemSetting(L"显示纠错标记", L"纠错得到的候选末尾显示 * 号，便于和正常候选区分；不影响上屏文字",
                         Toggle(context, "quanpin.autocorrect_marker"), false, true)}));

    // ---- 模糊音 ----
    {
        auto master = BindToggle(context, "input.fuzzy_pinyin");
        const std::vector<std::pair<const wchar_t *, const char *>> initialRules = {
            {L"z ⇄ zh", "fuzzy_z_zh"}, {L"c ⇄ ch", "fuzzy_c_ch"}, {L"s ⇄ sh", "fuzzy_s_sh"},
            {L"n ⇄ l", "fuzzy_n_l"},   {L"f ⇄ h", "fuzzy_f_h"},   {L"r ⇄ l", "fuzzy_r_l"}};
        const std::vector<std::pair<const wchar_t *, const char *>> finalRules = {{L"an ⇄ ang", "fuzzy_an_ang"},
                                                                                  {L"en ⇄ eng", "fuzzy_en_eng"},
                                                                                  {L"in ⇄ ing", "fuzzy_in_ing"},
                                                                                  {L"ian ⇄ iang", "fuzzy_ian_iang"},
                                                                                  {L"uan ⇄ uang", "fuzzy_uan_uang"}};
        std::vector<VisualPtr> initials;
        for (const auto &[label, key] : initialRules)
            initials.push_back(BindCheck(context, label, std::string("input.") + key));
        std::vector<VisualPtr> finals;
        for (const auto &[label, key] : finalRules)
            finals.push_back(BindCheck(context, label, std::string("input.") + key));
        auto initialList = OptionList(initials);
        auto finalList = OptionList(finals);
        s->fuzzyRules = {std::make_shared<Dimmable>(initialList), std::make_shared<Dimmable>(finalList)};
        s->fuzzyHint = std::make_shared<Hideable>(DisabledHint(), false);
        auto details =
            Col({Description(L"开启后两个读音互相匹配，如输入 zhang 也可命中 zang 开头的词；全拼与双拼均生效", 0.0f),
                 Padded(MakeSubTitle(L"声母"), {0.0f, 2.0f, 0.0f, 2.0f}), s->fuzzyRules[0],
                 Padded(MakeSubTitle(L"韵母"), {0.0f, 2.0f, 0.0f, 2.0f}), s->fuzzyRules[1], s->fuzzyHint});
        auto section = MakeToggleSection(L"模糊音", details);
        page.AddSection(Col({std::make_shared<SettingRow>(section.expander, master), section.details}));
    }

    // ---- 候选词翻译 ----
    {
        auto master = std::make_shared<ToggleSwitch>(false);
        auto showPos = BindToggle(context, "general.candidate_translation_show_pos");
        s->showPosBlock = std::make_shared<Dimmable>(showPos, 1.0f);
        auto singleSense = BindToggle(context, "general.candidate_translation_single_sense");
        s->singleSenseBlock = std::make_shared<Dimmable>(singleSense, 1.0f);
        Dropdown::Options language;
        language.minWidth = 140.0f;
        language.menuMinWidth = 140.0f;
        auto target = BindDropdown(context, "translation.target_language",
                                   Options({{"en", L"英语"},
                                            {"fr", L"法语"},
                                            {"ja", L"日语"},
                                            {"es", L"西班牙语"},
                                            {"ru", L"俄语"},
                                            {"de", L"德语"},
                                            {"ko", L"韩语"},
                                            {"th", L"泰语"},
                                            {"vi", L"越南语"},
                                            {"it", L"意大利语"}}),
                                   language);
        // pointer-events: none on the rows and grids while the master switch is off.
        auto blockInput = [s](VisualPtr visual) {
            auto dim = std::make_shared<Dimmable>(std::move(visual), 1.0f);
            s->translationInputs.push_back(dim);
            return dim;
        };
        auto heading = [](std::wstring title, std::wstring description) {
            auto block = MakeTitleBlock(std::move(title), std::move(description));
            block->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
            return block;
        };
        auto grid = [](std::vector<std::pair<VisualPtr, bool>> items) {
            auto g = std::make_shared<FieldGrid>();
            for (const auto &[item, wide] : items)
                g->Add(item, wide);
            g->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
            return g;
        };

        s->aiSummary = std::make_shared<ApiField>(L"当前服务商与模型", L"未配置", false, true);
        auto ai =
            Col({heading(L"复用 AI 配置", L"使用「整句翻译」页当前服务商的接口地址、Token 与模型，无需在此重复填写"),
                 blockInput(grid({{s->aiSummary, true}}))});

        TextStyle warningStyle;
        warningStyle.size = kFontCaption;
        s->warning = std::make_shared<Label>(L"请先在「整句翻译」页面填写接口地址、Token 和模型", warningStyle);
        s->warning->SetColor(Hex(0xD7A64A));
        s->warning->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
        s->warningBox = std::make_shared<Hideable>(s->warning, true);
        s->credentialTest = std::make_unique<CredentialTest>(
            context, []() { return std::string("translation.ai"); }, []() { return ConfigMap{}; },
            [s]() { return s->AiState(); });

        auto options = Col(
            {std::make_shared<Divider>(Divider::Kind::Option),
             blockInput(LanguageRow(L"显示词性", L"显示译文中的 n.、v. 等词性标记，关闭后仅显示释义", s->showPosBlock)),
             std::make_shared<Divider>(Divider::Kind::Option),
             blockInput(LanguageRow(L"只显示单条释义", L"每个候选只显示第一条译文释义；Ctrl+Enter 仍可选择全部释义上屏",
                                    s->singleSenseBlock)),
             std::make_shared<Divider>(Divider::Kind::Option),
             blockInput(
                 LanguageRow(L"目标语种", L"英语优先使用本地词库；本地未命中时使用已配置的 OpenAI 兼容接口", target)),
             std::make_shared<Divider>(Divider::Kind::Option), ai, s->warningBox, s->credentialTest->View()});
        s->translationOptions = std::make_shared<OpacityBox>(options);
        s->translationOptions->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        master->SetOnChanged([s, model](bool on) {
            model->Update("general.candidate_translations", on);
            s->SetTranslationsEnabled(on);
        });
        page.AddSection(
            Col({MakeRow(L"候选词翻译", L"在候选窗口中显示中文与所选语种的互译，每项最多两个简短释义", master),
                 s->translationOptions}));
        s->translationsToggle = master;
    }

    // ---- 以词定字 ----
    {
        s->wordKeysBrackets = PaddedRadio(s->wordKeys->Add(L"[ / ]", "brackets"));
        s->wordKeysMinusEqual = PaddedRadio(s->wordKeys->Add(L"- / =", "minus_equal"));
        s->wordKeys->SetValue("brackets");
        s->wordKeysMinusEqual->SetDisabled(true);
        s->wordKeys->SetOnChanged(
            [model](const std::string &value) { model->Update("input.word_to_character_keys", value); });
        auto keys = std::make_shared<TopRuled>(
            Col({MakeSubTitle(L"以词定字快捷键"), OptionList({s->wordKeysBrackets, s->wordKeysMinusEqual})}), 16.0f);
        keys->SetMargin({0.0f, 18.0f, 0.0f, 0.0f});
        page.AddSection(Col({MakeRow(L"以词定字", L"开启后，按所选键组的左键上屏高亮候选的首个汉字，右键上屏末个汉字",
                                     Toggle(context, "input.word_to_character")),
                             keys}));
    }

    page.AddSection(MakeRow(L"Esc 保留已选词",
                            L"造词时按 Esc 只清除还没选的拼音、保留已选的词，再按一次 Esc 整体取消（小狼毫风格）",
                            Toggle(context, "input.escape_keeps_selected_word")));
    page.AddSection(MakeRow(L"回车上屏英文时入库",
                            L"按回车上屏输入的英文时，把这个单词写入英文词库，之后可作为候选出现",
                            Toggle(context, "input.enter_learns_english_word")));

    // ---- 中英混输 ----
    {
        Dropdown::Options mixed;
        mixed.minWidth = 110.0f;
        mixed.menuMinWidth = 110.0f;
        auto minChars = BindDropdown(context, "general.cn_en_mixed_input_min_chars", NumberOptions(1, 8), mixed,
                                     ValueKind::Integer);
        auto triggerRow = MakeRow(L"英文触发字符数", L"预编辑字母达到该长度后才出现英文候选项", minChars);
        auto triggerBlock = std::make_shared<Dimmable>(triggerRow);
        std::weak_ptr<Dimmable> weakTrigger = triggerBlock;
        context.OnConfig([weakTrigger, model]() {
            if (auto block = weakTrigger.lock())
                block->SetDisabled(!model->GetBool("general.cn_en_mixed_input"));
        });
        page.AddSection(
            Col({MakeRow(L"中英混输", L"全拼 / 双拼输入中文时，在候选项中补充英文单词",
                         Toggle(context, "general.cn_en_mixed_input")),
                 std::make_shared<Divider>(Divider::Kind::Option), Padded(triggerBlock, {0.0f, 8.0f, 0.0f, 0.0f})}));
    }

    // ---- 固定标点 ----
    {
        auto follow = PaddedRadio(s->punctuationLock->Add(L"跟随中英文状态", "follow"));
        auto chinese = PaddedRadio(s->punctuationLock->Add(L"始终使用中文标点", "chinese"));
        auto english = PaddedRadio(s->punctuationLock->Add(L"始终使用英文标点", "english"));
        s->punctuationLock->SetValue("follow");
        s->punctuationLock->SetOnChanged(
            [model](const std::string &value) { model->Update("input.punctuation_lock", value); });
        page.AddSection(Col({MakeTitle(L"固定标点"), Description(L"切换中英文时的标点形态，三者互斥"),
                             OptionList({follow, chinese, english})}));
    }

    // ---- 顿号自定义 ----
    {
        std::vector<VisualPtr> keys;
        for (auto &check : AtLeastOneChecks(context, {{L"\\ 反斜杠", "input.enumeration_comma_backslash"},
                                                      {L"/ 斜杠", "input.enumeration_comma_slash"}}))
            keys.push_back(check);
        page.AddSection(Col({MakeTitle(L"顿号自定义"),
                             Description(L"中文标点状态下用哪些键输出顿号「、」，至少保留一个；未勾选的键按原样输出"),
                             OptionList(keys)}));
    }

    // ---- 智能标点 ----
    {
        auto master = BindToggle(context, "input.smart_punctuation");
        auto option = [s, &context](const char *path) {
            auto toggle = BindToggle(context, path);
            s->smartOptions.push_back(toggle);
            return toggle;
        };
        s->smartHint = std::make_shared<Hideable>(DisabledHint(), false);
        auto details = Col({Description(L"中文标点模式下的标点自动转换", 0.0f),
                            DetailsRow(L"中文标点后按空格转换",
                                       L"。，！？；：、 以及单独出现的 “ ” 【 】 《 》 （ ） 转为对应英文标点",
                                       option("input.smart_punctuation_space_convert")),
                            DetailsRow(L"同键转回中文", L"转换或直出的英文标点，2 秒内再按同一标点键转回中文",
                                       option("input.smart_punctuation_repeat_to_chinese")),
                            DetailsRow(L"数字后直出", L"数字后输入 , . : 直接输出英文标点（如 3.14）",
                                       option("input.smart_punctuation_direct_digit")),
                            DetailsRow(L"字母后直出", L"字母后输入 , . : 直接输出英文标点",
                                       option("input.smart_punctuation_direct_letter")),
                            s->smartHint});
        auto section = MakeToggleSection(L"智能标点", details);
        page.AddSection(Col({std::make_shared<SettingRow>(section.expander, master), section.details}));
    }

    page.AddSection(MakeRow(L"成对标点自动补全", L"输入左侧符号时自动补全右侧符号，并将光标置于中间",
                            Toggle(context, "input.paired_punctuation")));
    page.AddSection(MakeRow(
        L"默认中英文", L"",
        BindDropdown(context, "input.default_ime_mode", Options({{"chinese", L"中文"}, {"english", L"英文"}}))));
    page.AddSection(MakeRow(
        L"中英文状态", L"",
        BindDropdown(context, "input.ime_mode_scope", Options({{"app", L"按应用记忆"}, {"global", L"全局统一"}}))));

    // ---- 整句候选 ----
    {
        auto content =
            Col({FrequencyRow(SubBlock(L"Trigram 模型整句", L"使用三元语言模型生成整句候选"),
                              Toggle(context, "association.sentence_wordlattice")),
                 FrequencyRow(
                     SubBlock(L"去重后补充次选", L"某个模型的首选与已有候选重复时，显示该模型排名最高的下一条不同结果"),
                     Toggle(context, "association.sentence_show_next_on_duplicate")),
                 FrequencyRow(SubBlock(L"显示整句来源标签", L"在整句候选后显示〔Trigram〕等来源标签"),
                              Toggle(context, "association.sentence_source_badge"))});
        content->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        page.AddSection(Col({MakeTitleBlock(L"整句候选", L"输入多个拼音音节时，提供整句候选"), content}));
    }

    // ---- 拼音方案调频 ----
    {
        Dropdown::Options frequency;
        frequency.minWidth = 110.0f;
        frequency.menuMinWidth = 110.0f;
        auto content = Col({FrequencyRow(MakeSubTitle(L"调频方式"), BindDropdown(context, "frequency_adjustment.mode",
                                                                                 Options({{"disabled", L"关闭"},
                                                                                          {"pin", L"一次置顶"},
                                                                                          {"halve", L"折半调频"},
                                                                                          {"linear", L"线性调频"},
                                                                                          {"promote", L"一次置前"}}),
                                                                                 frequency)),
                            std::make_shared<Divider>(Divider::Kind::Option),
                            FrequencyRow(MakeSubTitle(L"触发频次(第几次上屏触发)"),
                                         BindDropdown(context, "frequency_adjustment.trigger_count",
                                                      NumberOptions(1, 6), frequency, ValueKind::Integer)),
                            std::make_shared<Divider>(Divider::Kind::Option),
                            FrequencyRow(MakeSubTitle(L"线性调频步长"),
                                         BindDropdown(context, "frequency_adjustment.linear_step", NumberOptions(1, 6),
                                                      frequency, ValueKind::Integer))});
        content->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        page.AddSection(Col({MakeTitle(L"拼音方案调频"), content}));
    }

    // ---- Snapshot -> page (config-sync.ts) ----
    std::weak_ptr<InputPage> weakState = state;
    context.OnConfig([weakState, model, host]() {
        auto state = weakState.lock();
        if (!state)
            return;
        InputPage *s = state.get();
        const std::string schema = model->GetString("input.schema");
        if (schema == "quanpin" || schema == "shuangpin")
            s->schemeGroup->SetValue(schema);

        // Custom shuangpin schemas follow the built-in ones; broken ones are listed greyed out.
        if (const Json *schemas = model->Find("input.custom_shuangpin_schemas"); schemas && schemas->is_array())
        {
            std::vector<DropdownOption> options = BuiltinShuangpin();
            size_t broken = 0;
            size_t count = 0;
            for (const Json &entry : *schemas)
            {
                if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
                    !entry.contains("name") || !entry["name"].is_string())
                    continue;
                ++count;
                const bool error = !entry.value("error", std::string()).empty();
                broken += error ? 1 : 0;
                options.push_back({Widen(entry["name"].get<std::string>()), entry["id"].get<std::string>(), error, {}});
            }
            if (options.size() != s->shuangpin->GetOptions().size() || count > 0)
            {
                s->shuangpin->SetOptions(std::move(options));
                s->shuangpin->SetValue(model->GetString("input.shuangpin_schema"));
            }
            if (s->shuangpinRefreshPending)
            {
                s->shuangpinRefreshPending = false;
                PageTimers::Stop(s->shuangpinRefreshTimer);
                if (count == 0)
                    host->ShowToast(L"刷新成功，文件夹里还没有自定义双拼方案", true);
                else if (broken > 0)
                    host->ShowToast(L"找到 " + std::to_wstring(count) + L" 个自定义方案，其中 " +
                                        std::to_wstring(broken) + L" 个有错误，悬停在灰色方案上可查看原因",
                                    false);
                else
                    host->ShowToast(L"刷新成功，找到 " + std::to_wstring(count) + L" 个自定义方案", true);
            }
        }
        if (const Json *directory = model->Find("input.custom_shuangpin_directory");
            directory && directory->is_string())
        {
            s->shuangpinDirectory->SetText(L"文件夹：" + Widen(directory->get<std::string>()));
            s->shuangpinDirectoryBox->SetVisible(true);
        }

        // 以词定字: a key pair that pages candidates cannot also pick characters.
        if (const Json *paging = model->Find("general.paging_brackets"); paging && paging->is_boolean())
            s->wordKeysBrackets->SetDisabled(paging->get<bool>());
        if (const Json *paging = model->Find("general.paging_minus_equal"); paging && paging->is_boolean())
            s->wordKeysMinusEqual->SetDisabled(paging->get<bool>());
        if (const Json *keys = model->Find("input.word_to_character_keys"); keys && keys->is_string())
            s->wordKeys->SetValue(keys->get<std::string>());
        const std::string lock = model->GetString("input.punctuation_lock");
        if (lock == "follow" || lock == "chinese" || lock == "english")
            s->punctuationLock->SetValue(lock);

        if (const Json *smart = model->Find("input.smart_punctuation"); smart && smart->is_boolean())
        {
            for (auto &toggle : s->smartOptions)
                toggle->SetDisabled(!smart->get<bool>());
            s->smartHint->SetVisible(!smart->get<bool>());
        }
        if (const Json *fuzzy = model->Find("input.fuzzy_pinyin"); fuzzy && fuzzy->is_boolean())
        {
            for (auto &rules : s->fuzzyRules)
                rules->SetDisabled(!fuzzy->get<bool>());
            s->fuzzyHint->SetVisible(!fuzzy->get<bool>());
        }

        if (const Json *translations = model->Find("general.candidate_translations");
            translations && translations->is_boolean())
        {
            s->translationsToggle->SetChecked(translations->get<bool>());
            s->SetTranslationsEnabled(translations->get<bool>());
        }
        s->SyncAiView();
    });

    auto stack = std::make_shared<Column>(24.0f);
    stack->Add(page.Build());
    stack->Add(BuildShortcutPage(context));
    return std::make_shared<OwnerBox>(stack, std::move(state));
}
} // namespace native_settings
