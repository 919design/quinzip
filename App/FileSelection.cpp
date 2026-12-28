#include "pch.h"
#include "Browser.h"
#include <winrt/Microsoft.UI.Xaml.Data.h>
#include <cmath>

namespace qz {
namespace {
using Windows::Foundation::Point;
using Windows::Foundation::Rect;

template<class T>
T findAncestor(DependencyObject element, DependencyObject const& limit = nullptr) {
    while (element && element != limit) {
        if (auto match = element.try_as<T>()) return match;
        element = Media::VisualTreeHelper::GetParent(element);
    }
    return nullptr;
}

std::set<uint32_t> selectionIndices(ListView const& view) {
    std::set<uint32_t> selection;
    for (auto const& item : view.SelectedItems()) selection.insert(unbox_value<uint32_t>(item));
    return selection;
}

double edgeScroll(float position, double extent) {
    constexpr double edge = 16;
    if (position < edge) return -std::clamp((edge - position) * 0.8, 4.0, 48.0);
    if (position > extent - edge) return std::clamp((position - extent + edge) * 0.8, 4.0, 48.0);
    return 0;
}

void changeRanges(ListView const& view, std::vector<uint32_t> const& indices, bool select) {
    for (size_t begin = 0; begin < indices.size();) {
        size_t end = begin + 1;
        while (end < indices.size() && indices[end] == indices[end - 1] + 1) ++end;
        Data::ItemIndexRange range(static_cast<int32_t>(indices[begin]), static_cast<uint32_t>(end - begin));
        if (select) view.SelectRange(range);
        else view.DeselectRange(range);
        begin = end;
    }
}
}

std::vector<Entry> Browser::selectedForDrag(ListViewItem const& row, bool destination) {
    const auto view = destination ? get<ListView>(L"DestList") : list;
    const auto id = destination ? destinationId : generation;
    if (dragPress && dragPress->row == row && dragPress->viewId == id) return dragPress->items;

    auto entryAt = [&](size_t index) -> Entry const* {
        if (destination) {
            if (index < destinationItems.entries.size()) return &destinationItems.entries[index];
        } else if (index < rows.size() && !listing.entries[rows[index]].parent) {
            return &listing.entries[rows[index]];
        }
        return nullptr;
    };
    const auto pressed = entryAt(static_cast<size_t>(view.IndexFromContainer(row)));
    if (!pressed) return {};
    if (!row.IsSelected()) return {*pressed};
    std::vector<Entry> items;
    for (auto const& item : view.SelectedItems())
        if (const auto entry = entryAt(unbox_value<uint32_t>(item))) items.push_back(*entry);
    if (items.empty()) items.push_back(*pressed);
    return items;
}

void Browser::rememberDragSelection(ListViewItem const& row, PointerRoutedEventArgs const& event, bool destination) {
    dragPress.reset();
    if (!event.GetCurrentPoint(row).Properties().IsLeftButtonPressed() || modal || outgoingDrag) return;
    dragPress = FileDragPress{row, selectedForDrag(row, destination), destination ? destinationId : generation};
}

void Browser::connectMarquee(Grid const& surface, ListView const& view, Border const& box, bool destination) {
    surface.AddHandler(UIElement::PointerPressedEvent(),
        box_value(PointerEventHandler([this, view, box, destination](auto const& sender, auto const& e) {
            beginMarquee(sender.template as<Grid>(), view, box, e, destination);
        })), true);
    surface.PointerMoved([this](auto const& sender, auto const& e) {
        if (!marquee || marquee->surface != sender || e.Pointer().PointerId() != marquee->pointer.PointerId()) return;
        marquee->cursor = e.GetCurrentPoint(marquee->surface).Position();
        updateMarquee(false);
        e.Handled(true);
    });
    surface.PointerReleased([this](auto const& sender, auto const& e) {
        if (!marquee || marquee->surface != sender || e.Pointer().PointerId() != marquee->pointer.PointerId()) return;
        if (!marquee->moved && !marquee->add && !marquee->toggle) applyMarqueeSelection({});
        finishMarquee();
        e.Handled(true);
    });
    surface.PointerCaptureLost([this](auto const& sender, auto const& e) {
        if (marquee && marquee->surface == sender && e.Pointer().PointerId() == marquee->pointer.PointerId())
            finishMarquee();
    });
    surface.PointerCanceled([this](auto const& sender, auto const& e) {
        if (marquee && marquee->surface == sender && e.Pointer().PointerId() == marquee->pointer.PointerId())
            finishMarquee(true);
    });
}

void Browser::beginMarquee(Grid const& surface, ListView const& view, Border const& box,
    PointerRoutedEventArgs const& event, bool destination) {
    if (marquee || modal || outgoingDrag || (destination ? destinationItems.entries.empty() : loading || rows.empty())) return;
    const auto pointer = event.Pointer();
    if (pointer.PointerDeviceType() != Microsoft::UI::Input::PointerDeviceType::Mouse) return;
    const auto point = event.GetCurrentPoint(surface);
    if (!point.Properties().IsLeftButtonPressed()) return;
    const auto hit = event.OriginalSource().try_as<DependencyObject>();
    if (findAncestor<ListViewItem>(hit, surface) || findAncestor<Primitives::ScrollBar>(hit, surface) ||
        findAncestor<Primitives::ButtonBase>(hit, surface)) return;

    const auto scroll = findAncestor<ScrollViewer>(view.ItemsPanelRoot(), view);
    if (!scroll || !surface.CapturePointer(pointer)) return;
    const auto position = point.Position();
    const Point anchor{position.X + static_cast<float>(scroll.HorizontalOffset()),
        position.Y + static_cast<float>(scroll.VerticalOffset())};
    const auto keys = event.KeyModifiers();
    const bool toggle = (keys & Mods::Control) == Mods::Control;
    const bool add = (keys & Mods::Shift) == Mods::Shift;
    auto current = selectionIndices(view);
    marquee = FileMarquee{surface, view, box, scroll, pointer, anchor, position, current, current, {},
        destination, toggle, add, false};
    dragPress.reset();
    view.Focus(FocusState::Pointer);
    marqueeTimer.Start();
    event.Handled(true);
}

void Browser::updateMarquee(bool scrollAtEdge) {
    if (!marquee) return;
    auto& gesture = *marquee;
    const auto panel = gesture.view.ItemsPanelRoot();
    if (!panel) { finishMarquee(); return; }

    auto offsetX = gesture.scroll.HorizontalOffset();
    auto offsetY = gesture.scroll.VerticalOffset();
    const auto width = std::min(gesture.surface.ActualWidth(), gesture.scroll.ViewportWidth());
    const auto height = std::min(gesture.surface.ActualHeight(), gesture.scroll.ViewportHeight());
    if (width <= 0 || height <= 0) return;
    const auto endX = std::clamp(static_cast<double>(gesture.cursor.X), 0.0, width) + offsetX;
    const auto endY = std::clamp(static_cast<double>(gesture.cursor.Y), 0.0, height) + offsetY;
    if (!gesture.moved && std::abs(endX - gesture.anchor.X) < 4 &&
        std::abs(endY - gesture.anchor.Y) < 4) return;
    gesture.moved = true;

    const auto left = std::min<double>(gesture.anchor.X, endX);
    const auto top = std::min<double>(gesture.anchor.Y, endY);
    const auto right = std::max<double>(gesture.anchor.X, endX);
    const auto bottom = std::max<double>(gesture.anchor.Y, endY);
    const auto visibleLeft = std::clamp(left - offsetX, 0.0, width);
    const auto visibleTop = std::clamp(top - offsetY, 0.0, height);
    Canvas::SetLeft(gesture.box, visibleLeft);
    Canvas::SetTop(gesture.box, visibleTop);
    gesture.box.Width(std::max(1.0, std::clamp(right - offsetX, 0.0, width) - visibleLeft));
    gesture.box.Height(std::max(1.0, std::clamp(bottom - offsetY, 0.0, height) - visibleTop));
    show(gesture.box, true);

    for (auto const& child : panel.Children()) {
        const auto row = child.try_as<ListViewItem>();
        if (!row || row.ActualHeight() <= 0 || row.ActualWidth() <= 0) continue;
        const auto index = gesture.view.IndexFromContainer(row);
        if (index < 0) continue;
        if (!gesture.destination && (static_cast<size_t>(index) >= rows.size() || listing.entries[rows[index]].parent)) continue;
        auto bounds = row.TransformToVisual(gesture.surface).TransformBounds(
            {0, 0, static_cast<float>(row.ActualWidth()), static_cast<float>(row.ActualHeight())});
        bounds.X += static_cast<float>(offsetX);
        bounds.Y += static_cast<float>(offsetY);
        gesture.bounds[static_cast<uint32_t>(index)] = bounds;
    }

    auto selection = gesture.toggle || gesture.add ? gesture.initial : std::set<uint32_t>{};
    for (auto const& [index, bounds] : gesture.bounds) {
        if (bounds.X < right && bounds.X + bounds.Width > left && bounds.Y < bottom &&
            bounds.Y + bounds.Height > top) {
            if (gesture.toggle && gesture.initial.contains(index)) selection.erase(index);
            else selection.insert(index);
        }
    }
    applyMarqueeSelection(selection);

    if (scrollAtEdge) {
        const auto x = std::clamp(offsetX + edgeScroll(gesture.cursor.X, width), 0.0, gesture.scroll.ScrollableWidth());
        const auto y = std::clamp(offsetY + edgeScroll(gesture.cursor.Y, height), 0.0, gesture.scroll.ScrollableHeight());
        if (x != offsetX || y != offsetY) gesture.scroll.ChangeView(box_value(x).as<Windows::Foundation::IReference<double>>(),
            box_value(y).as<Windows::Foundation::IReference<double>>(), nullptr, true);
    }
}

void Browser::applyMarqueeSelection(std::set<uint32_t> const& selection) {
    auto& gesture = *marquee;
    if (gesture.current == selection) return;
    std::vector<uint32_t> remove, add;
    std::set_difference(gesture.current.begin(), gesture.current.end(), selection.begin(), selection.end(),
        std::back_inserter(remove));
    std::set_difference(selection.begin(), selection.end(), gesture.current.begin(), gesture.current.end(),
        std::back_inserter(add));
    applyingMarquee = true;
    changeRanges(gesture.view, remove, false);
    changeRanges(gesture.view, add, true);
    applyingMarquee = false;
    gesture.current = selection;
    updateVisibleSelection(gesture.view);
    if (!gesture.destination) {
        feedback.clear();
        update();
        if (previewVisible()) loadPreview();
    }
}

void Browser::finishMarquee(bool restore) {
    if (!marquee) return;
    if (restore) applyMarqueeSelection(marquee->initial);
    auto gesture = std::move(*marquee);
    marquee.reset();
    marqueeTimer.Stop();
    show(gesture.box, false);
    gesture.surface.ReleasePointerCapture(gesture.pointer);
}
}
