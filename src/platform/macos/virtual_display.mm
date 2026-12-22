/**
 * @file src/platform/macos/virtual_display.mm
 * @brief Definitions for macOS CGVirtualDisplay management.
 */

// platform includes
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

// standard includes
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

// local includes
#include "src/logging.h"
#include "src/platform/macos/virtual_display.h"

/** @brief Private CoreGraphics descriptor used to configure a virtual display. */
@interface CGVirtualDisplayDescriptor: NSObject
@property (nonatomic, retain) dispatch_queue_t queue;  ///< Dispatch queue for display termination callbacks.
@property (nonatomic, copy) NSString *name;  ///< Display product name exposed to macOS.
@property (nonatomic) unsigned int maxPixelsWide;  ///< Maximum horizontal pixel count.
@property (nonatomic) unsigned int maxPixelsHigh;  ///< Maximum vertical pixel count.
@property (nonatomic) CGSize sizeInMillimeters;  ///< Reported physical panel dimensions.
@property (nonatomic) unsigned int serialNum;  ///< Virtual display serial number.
@property (nonatomic) unsigned int productID;  ///< Virtual display product identifier.
@property (nonatomic) unsigned int vendorID;  ///< Virtual display vendor identifier.
@property (nonatomic, copy) void (^terminationHandler)(id, id);  ///< Callback invoked if WindowServer destroys the display.
@property (nonatomic) CGPoint redPrimary;  ///< CIE chromaticity red primary.
@property (nonatomic) CGPoint greenPrimary;  ///< CIE chromaticity green primary.
@property (nonatomic) CGPoint bluePrimary;  ///< CIE chromaticity blue primary.
@property (nonatomic) CGPoint whitePoint;  ///< CIE chromaticity white point.
@end

/** @brief Private CoreGraphics mode entry attached to a virtual display. */
@interface CGVirtualDisplayMode: NSObject
@property (readonly, nonatomic) CGFloat refreshRate;  ///< Mode refresh rate in Hz.
@property (readonly, nonatomic) NSUInteger width;  ///< Mode width in pixels.
@property (readonly, nonatomic) NSUInteger height;  ///< Mode height in pixels.
- (instancetype)initWithWidth:(NSUInteger)width height:(NSUInteger)height refreshRate:(CGFloat)refreshRate;
@end

/** @brief Private CoreGraphics settings payload applied to a virtual display. */
@interface CGVirtualDisplaySettings: NSObject
@property (nonatomic) unsigned int hiDPI;  ///< Whether HiDPI scaling is requested.
@property (nonatomic, retain) NSArray<CGVirtualDisplayMode *> *modes;  ///< Available display modes, with the preferred mode first.
@end

/** @brief Private CoreGraphics userspace virtual display instance. */
@interface CGVirtualDisplay: NSObject
@property (readonly, nonatomic) CGDirectDisplayID displayID;  ///< Assigned CoreGraphics display identifier.
- (instancetype)initWithDescriptor:(CGVirtualDisplayDescriptor *)descriptor;
- (BOOL)applySettings:(CGVirtualDisplaySettings *)settings;
@end

namespace platf::macos::virtual_display {
  using namespace std::literals;

  namespace {
    constexpr unsigned int MIN_VIRTUAL_WIDTH = 640;
    constexpr unsigned int MIN_VIRTUAL_HEIGHT = 480;
    constexpr unsigned int MAX_VIRTUAL_WIDTH = 3840;
    constexpr unsigned int MAX_VIRTUAL_HEIGHT = 2160;
    constexpr unsigned int MIN_VIRTUAL_REFRESH = 30;
    constexpr unsigned int MAX_VIRTUAL_REFRESH = 120;
    constexpr std::uint32_t VENDOR_ID = 0x534C;
    constexpr std::uint32_t PRODUCT_ID = 0x0001;
    constexpr std::uint32_t SERIAL_NUM = 0x0001;

    /** @brief Resolved private CoreGraphics classes, or nil if unavailable. */
    struct runtime_classes_t {
      Class descriptor {Nil};  ///< CGVirtualDisplayDescriptor class.
      Class settings {Nil};  ///< CGVirtualDisplaySettings class.
      Class mode {Nil};  ///< CGVirtualDisplayMode class.
      Class display {Nil};  ///< CGVirtualDisplay class.

      /** @brief Report whether all required classes exist in the Objective-C runtime. */
      [[nodiscard]] bool valid() const {
        return descriptor != Nil && settings != Nil && mode != Nil && display != Nil;
      }
    };

    /** @brief Global state for the single SideLantern-owned macOS virtual display. */
    struct manager_state_t {
      std::mutex op_mutex;  ///< Serializes public lifecycle transitions (`enable`, `update_mode`, `disable`).
      std::mutex mutex;  ///< Leaf mutex guarding state fields shared with WindowServer's `terminationHandler` and status queries.
      CGVirtualDisplay *display {nil};  ///< Retained CGVirtualDisplay instance while active.
      dispatch_queue_t queue {nullptr};  ///< Dedicated serial queue for WindowServer callbacks.
      std::uint32_t display_id {0};  ///< CoreGraphics ID of the active virtual display.
      std::optional<mode_t> current_mode;  ///< Last applied mode for fallback reporting.
      std::vector<mode_t> registered_settings_modes;  ///< Logical modes currently applied on `display`.
      std::uint64_t generation {0};  ///< Monotonic generation protecting stale termination callbacks.
    };

    manager_state_t &state() {
      static auto *instance = new manager_state_t();
      return *instance;
    }

    runtime_classes_t load_classes() {
      return {
        .descriptor = NSClassFromString(@"CGVirtualDisplayDescriptor"),
        .settings = NSClassFromString(@"CGVirtualDisplaySettings"),
        .mode = NSClassFromString(@"CGVirtualDisplayMode"),
        .display = NSClassFromString(@"CGVirtualDisplay"),
      };
    }

    /** @brief Active CoreGraphics mode metadata including both physical backing pixels and logical points. */
    struct active_cg_mode_t {
      mode_t physical_mode;  ///< Physical backing pixel dimensions and refresh rate.
      unsigned int logical_width {0};  ///< Logical desktop width in points.
      unsigned int logical_height {0};  ///< Logical desktop height in points.
      bool is_hidpi {false};  ///< True when backing pixels exceed logical dimensions.
    };

    bool valid_mode(const mode_t &mode) {
      return mode.width >= MIN_VIRTUAL_WIDTH && mode.width <= MAX_VIRTUAL_WIDTH &&
             mode.height >= MIN_VIRTUAL_HEIGHT && mode.height <= MAX_VIRTUAL_HEIGHT &&
             (mode.width % 2U) == 0U && (mode.height % 2U) == 0U &&
             mode.refresh_rate >= MIN_VIRTUAL_REFRESH && mode.refresh_rate <= MAX_VIRTUAL_REFRESH;
    }

    std::optional<active_cg_mode_t> read_active_cg_mode(
      std::uint32_t display_id,
      std::optional<unsigned int> fallback_refresh = std::nullopt,
      std::optional<mode_t> expected_physical = std::nullopt
    ) {
      if (display_id == 0 || !CGDisplayIsActive(display_id)) {
        return std::nullopt;
      }
      CGDisplayModeRef cg_mode = CGDisplayCopyDisplayMode(display_id);
      if (!cg_mode) {
        // While mirrored on macOS 27.2.1+, CGDisplayCopyDisplayMode can return nullptr even though
        // CGDisplayPixelsWide/High report the active logical dimensions.
        const auto logical_w = static_cast<unsigned int>(CGDisplayPixelsWide(display_id));
        const auto logical_h = static_cast<unsigned int>(CGDisplayPixelsHigh(display_id));
        if (logical_w == 0 || logical_h == 0) {
          return std::nullopt;
        }
        const unsigned int refresh = fallback_refresh.value_or(
          expected_physical ? expected_physical->refresh_rate : DEFAULT_MODE.refresh_rate
        );
        if (expected_physical && prefer_hidpi_for_mode(*expected_physical) &&
            logical_w * 2U == expected_physical->width && logical_h * 2U == expected_physical->height) {
          return active_cg_mode_t {
            .physical_mode = mode_t {expected_physical->width, expected_physical->height, refresh},
            .logical_width = logical_w,
            .logical_height = logical_h,
            .is_hidpi = true,
          };
        }
        return active_cg_mode_t {
          .physical_mode = mode_t {logical_w, logical_h, refresh},
          .logical_width = logical_w,
          .logical_height = logical_h,
          .is_hidpi = false,
        };
      }
      const auto logical_w = static_cast<unsigned int>(CGDisplayModeGetWidth(cg_mode));
      const auto logical_h = static_cast<unsigned int>(CGDisplayModeGetHeight(cg_mode));
      auto pixel_w = static_cast<unsigned int>(CGDisplayModeGetPixelWidth(cg_mode));
      auto pixel_h = static_cast<unsigned int>(CGDisplayModeGetPixelHeight(cg_mode));
      if (pixel_w == 0 || pixel_h == 0) {
        pixel_w = logical_w;
        pixel_h = logical_h;
      }
      const double raw_rate = CGDisplayModeGetRefreshRate(cg_mode);
      CGDisplayModeRelease(cg_mode);
      if (pixel_w == 0 || pixel_h == 0) {
        return std::nullopt;
      }
      const auto refresh = raw_rate > 1.0 ?
                             static_cast<unsigned int>(std::llround(raw_rate)) :
                             fallback_refresh.value_or(expected_physical ? expected_physical->refresh_rate : DEFAULT_MODE.refresh_rate);
      const bool is_hidpi = (logical_w > 0 && pixel_w > logical_w) || (logical_h > 0 && pixel_h > logical_h);
      return active_cg_mode_t {
        .physical_mode = mode_t {pixel_w, pixel_h, refresh},
        .logical_width = logical_w > 0 ? logical_w : pixel_w,
        .logical_height = logical_h > 0 ? logical_h : pixel_h,
        .is_hidpi = is_hidpi,
      };
    }

    bool settings_modes_already_registered(
      const std::vector<mode_t> &registered,
      const std::vector<mode_t> &required
    ) {
      return std::ranges::all_of(required, [&](const mode_t &mode) {
        return std::ranges::find(registered, mode) != registered.end();
      });
    }

    CGVirtualDisplaySettings *build_settings(const runtime_classes_t &classes, const std::vector<mode_t> &logical_modes) {
      NSMutableArray<CGVirtualDisplayMode *> *mode_list = [[NSMutableArray alloc] init];
      for (const auto &candidate : logical_modes) {
        CGVirtualDisplayMode *item = [[classes.mode alloc]
          initWithWidth:candidate.width
                 height:candidate.height
            refreshRate:static_cast<CGFloat>(candidate.refresh_rate)];
        if (item) {
          [mode_list addObject:item];
          [item release];
        }
      }

      CGVirtualDisplaySettings *settings = [[classes.settings alloc] init];
      // Enable native macOS Retina HiDPI scaling so CGVirtualDisplayMode logical entries expose
      // crisp 2x backing modes (up to DESCRIPTOR_MAX_PIXELS_WIDE x DESCRIPTOR_MAX_PIXELS_HIGH)
      // alongside 1x LoDPI modes in CoreGraphics and System Settings -> Displays.
      settings.hiDPI = 1;
      settings.modes = mode_list;
      [mode_list release];
      return settings;
    }

    bool is_display_in_online_list(std::uint32_t display_id) {
      if (display_id == 0) {
        return false;
      }
      std::uint32_t count = 0;
      if (CGGetOnlineDisplayList(0, nullptr, &count) != kCGErrorSuccess || count == 0) {
        return false;
      }
      std::vector<CGDirectDisplayID> ids(count);
      if (CGGetOnlineDisplayList(count, ids.data(), &count) != kCGErrorSuccess || count == 0) {
        return false;
      }
      ids.resize(count);
      return std::ranges::find(ids, display_id) != ids.end();
    }

    bool wait_for_display_active(std::uint32_t display_id) {
      if (display_id == 0) {
        return false;
      }
      const auto deadline = std::chrono::steady_clock::now() + 2s;
      while (std::chrono::steady_clock::now() < deadline) {
        if (CGDisplayIsActive(display_id)) {
          return true;
        }
        std::this_thread::sleep_for(50ms);
      }
      return CGDisplayIsActive(display_id) != 0;
    }

    bool apply_cg_display_mode(std::uint32_t display_id, const mode_t &target, bool after_settings_change = false) {
      const bool prefer_hidpi = prefer_hidpi_for_mode(target);
      if (!after_settings_change) {
        if (const auto current = read_active_cg_mode(display_id, target.refresh_rate, target);
            current && current->physical_mode == target && current->is_hidpi == prefer_hidpi) {
          return true;
        }
      }

      const void *option_keys[] = {kCGDisplayShowDuplicateLowResolutionModes};
      const void *option_values[] = {kCFBooleanTrue};
      CFDictionaryRef mode_options = CFDictionaryCreate(
        kCFAllocatorDefault,
        option_keys,
        option_values,
        1,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks
      );

      const auto deadline = std::chrono::steady_clock::now() + 2s;
      while (std::chrono::steady_clock::now() < deadline) {
        CFArrayRef modes_ref = CGDisplayCopyAllDisplayModes(display_id, mode_options);
        if (modes_ref) {
          const CFIndex count = CFArrayGetCount(modes_ref);
          std::vector<cg_mode_candidate_t> candidates;
          candidates.reserve(static_cast<std::size_t>(count));
          for (CFIndex i = 0; i < count; ++i) {
            auto candidate = static_cast<CGDisplayModeRef>(const_cast<void *>(CFArrayGetValueAtIndex(modes_ref, i)));
            if (!candidate) {
              candidates.push_back({});
              continue;
            }
            const auto lw = static_cast<unsigned int>(CGDisplayModeGetWidth(candidate));
            const auto lh = static_cast<unsigned int>(CGDisplayModeGetHeight(candidate));
            auto pw = static_cast<unsigned int>(CGDisplayModeGetPixelWidth(candidate));
            auto ph = static_cast<unsigned int>(CGDisplayModeGetPixelHeight(candidate));
            if (pw == 0 || ph == 0) {
              pw = lw;
              ph = lh;
            }
            const double raw_rate = CGDisplayModeGetRefreshRate(candidate);
            const auto refresh = raw_rate > 1.0 ? static_cast<unsigned int>(std::llround(raw_rate)) : DEFAULT_MODE.refresh_rate;
            candidates.push_back(cg_mode_candidate_t {
              .logical_width = lw > 0 ? lw : pw,
              .logical_height = lh > 0 ? lh : ph,
              .pixel_width = pw,
              .pixel_height = ph,
              .refresh_rate = refresh,
              .usable_for_desktop_gui = CGDisplayModeIsUsableForDesktopGUI(candidate),
            });
          }

          if (const auto match_index = select_matching_cg_mode(candidates, target, prefer_hidpi)) {
            auto match = static_cast<CGDisplayModeRef>(const_cast<void *>(CFArrayGetValueAtIndex(modes_ref, static_cast<CFIndex>(*match_index))));
            const bool matched_is_hidpi = candidates[*match_index].is_hidpi();
            const CGError err = match ? CGDisplaySetDisplayMode(display_id, match, nullptr) : kCGErrorFailure;
            CFRelease(modes_ref);
            if (err == kCGErrorSuccess) {
              // Wait for CoreGraphics to publish the switched mode and, after an async applySettings:
              // rebuild, verify WindowServer does not snap the display back to its default mode.
              const auto confirm_deadline = std::min(deadline, std::chrono::steady_clock::now() + 300ms);
              bool confirmed = false;
              while (std::chrono::steady_clock::now() < confirm_deadline) {
                if (const auto active = read_active_cg_mode(display_id, target.refresh_rate, target);
                    active && active->physical_mode.width == target.width &&
                    active->physical_mode.height == target.height &&
                    active->is_hidpi == matched_is_hidpi) {
                  confirmed = true;
                  break;
                }
                std::this_thread::sleep_for(25ms);
              }
              if (confirmed && after_settings_change) {
                std::this_thread::sleep_for(150ms);
                const auto settled = read_active_cg_mode(display_id, target.refresh_rate, target);
                confirmed = settled && settled->physical_mode.width == target.width &&
                            settled->physical_mode.height == target.height &&
                            settled->is_hidpi == matched_is_hidpi;
              }
              if (confirmed) {
                if (mode_options) {
                  CFRelease(mode_options);
                }
                return true;
              }
              // WindowServer may have just finished applying applySettings: and reset the mode; retry.
              continue;
            }
            if (mode_options) {
              CFRelease(mode_options);
            }
            BOOST_LOG(warning) << "CGDisplaySetDisplayMode failed for virtual display "sv << display_id << ": "sv << err;
            return false;
          }
          CFRelease(modes_ref);
        }
        std::this_thread::sleep_for(50ms);
      }
      if (mode_options) {
        CFRelease(mode_options);
      }
      // While mirrored, CGDisplayCopyDisplayMode/AllDisplayModes may be unavailable even though
      // CoreGraphics reports the active logical dimensions via CGDisplayPixelsWide/High.
      if (CGDisplayIsActive(display_id) && CGDisplayIsInMirrorSet(display_id)) {
        const auto width = static_cast<unsigned int>(CGDisplayPixelsWide(display_id));
        const auto height = static_cast<unsigned int>(CGDisplayPixelsHigh(display_id));
        if (mirrored_logical_size_matches_target(width, height, target, prefer_hidpi)) {
          BOOST_LOG(debug) << "Mirrored virtual display "sv << display_id
                           << " reports matching logical dimensions "sv << width << 'x' << height
                           << " for target "sv << target.width << 'x' << target.height
                           << (prefer_hidpi ? " (HiDPI 2x)"sv : " (1x)"sv)
                           << " without explicit CGDisplayMode switch."sv;
          return true;
        }
      }
      return false;
    }

    /**
     * @brief Tear down the active virtual display and wait for WindowServer removal.
     *
     * Caller must hold `state().op_mutex` and must NOT hold `state().mutex`.
     *
     * @return True after teardown completes.
     */
    bool disable_locked() {
      std::uint32_t old_id = 0;
      CGVirtualDisplay *old_display = nil;
      {
        std::lock_guard lock {state().mutex};
        ++state().generation;
        if (state().display) {
          old_id = state().display_id;
          old_display = state().display;
          state().display = nil;
          state().display_id = 0;
          state().current_mode.reset();
          state().registered_settings_modes.clear();
        }
      }

      if (old_display) {
        @autoreleasepool {
          [old_display release];
        }
        BOOST_LOG(info) << "Disabled macOS virtual display (CGDirectDisplayID="sv << old_id << ")"sv;
      }

      if (old_id != 0 && is_display_in_online_list(old_id)) {
        // Hold display-sleep prevention while polling async WindowServer teardown.
        // Check CGGetOnlineDisplayList instead of CGDisplayIsOnline because CGDisplayIsOnline
        // can stay non-zero for seconds after macOS 27.2.1 removes the virtual display.
        IOPMAssertionID assertion = kIOPMNullAssertionID;
        const IOReturn rc = IOPMAssertionCreateWithName(
          kIOPMAssertPreventUserIdleDisplaySleep,
          kIOPMAssertionLevelOn,
          CFSTR("SideLantern virtual display teardown"),
          &assertion
        );
        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + 2000ms;
        while (is_display_in_online_list(old_id) && std::chrono::steady_clock::now() < deadline) {
          std::this_thread::sleep_for(50ms);
        }
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        if (is_display_in_online_list(old_id)) {
          BOOST_LOG(warning) << "Timed out after "sv << elapsed_ms
                             << "ms waiting for macOS virtual display "sv << old_id << " to leave online display list."sv;
        } else {
          BOOST_LOG(debug) << "macOS virtual display "sv << old_id << " went offline in "sv << elapsed_ms << "ms."sv;
        }
        if (rc == kIOReturnSuccess && assertion != kIOPMNullAssertionID) {
          (void) IOPMAssertionRelease(assertion);
        }
      }
      return true;
    }
  }  // namespace

  bool is_available() {
    @autoreleasepool {
      return load_classes().valid();
    }
  }

  const std::vector<mode_t> &supported_modes() {
    static const std::vector<mode_t> presets {
      {1280, 720, 60},
      {1600, 900, 60},
      {1920, 1080, 60},
      {1920, 1080, 120},
      {1920, 1200, 60},
      {2388, 1668, 60},
      {2388, 1668, 120},
      {2560, 1440, 60},
      {2560, 1440, 120},
      {2560, 1600, 60},
      {2560, 1600, 120},
      {2732, 2048, 60},
      {2732, 2048, 120},
      {3440, 1440, 60},
      {3440, 1440, 120},
      {3840, 2160, 60},
      {3840, 2160, 120},
    };
    return presets;
  }

  std::optional<mode_t> sanitize_requested_mode(int width, int height, int refresh_rate) {
    if (width <= 0 || height <= 0) {
      return std::nullopt;
    }

    double scaled_width = static_cast<double>(width);
    double scaled_height = static_cast<double>(height);
    if (scaled_width > static_cast<double>(MAX_VIRTUAL_WIDTH) || scaled_height > static_cast<double>(MAX_VIRTUAL_HEIGHT)) {
      const double scale = std::min(
        static_cast<double>(MAX_VIRTUAL_WIDTH) / scaled_width,
        static_cast<double>(MAX_VIRTUAL_HEIGHT) / scaled_height
      );
      scaled_width = std::floor(scaled_width * scale);
      scaled_height = std::floor(scaled_height * scale);
    }

    const unsigned int even_width = static_cast<unsigned int>(scaled_width) & ~1U;
    const unsigned int even_height = static_cast<unsigned int>(scaled_height) & ~1U;
    const unsigned int clamped_refresh = refresh_rate > 0 ?
                                           std::clamp(static_cast<unsigned int>(refresh_rate), MIN_VIRTUAL_REFRESH, MAX_VIRTUAL_REFRESH) :
                                           DEFAULT_MODE.refresh_rate;

    const mode_t candidate {even_width, even_height, clamped_refresh};
    if (!valid_mode(candidate)) {
      return std::nullopt;
    }
    return candidate;
  }

  mode_t resolve_extend_mode(int width, int height, int refresh_rate, std::optional<mode_t> preferred_mode) {
    if (const auto sanitized = sanitize_requested_mode(width, height, refresh_rate)) {
      return *sanitized;
    }
    if (preferred_mode && valid_mode(*preferred_mode)) {
      return *preferred_mode;
    }
    return DEFAULT_MODE;
  }

  std::vector<mode_t> ordered_modes_for_primary(const mode_t &primary_mode) {
    std::vector<mode_t> ordered;
    const auto &presets = supported_modes();
    ordered.reserve(presets.size() + 1);
    ordered.push_back(primary_mode);
    for (const auto &preset : presets) {
      if (preset != primary_mode) {
        ordered.push_back(preset);
      }
    }
    return ordered;
  }

  bool prefer_hidpi_for_mode(const mode_t &mode) {
    return mode.width >= HIDPI_MIN_PHYSICAL_WIDTH &&
           mode.height >= 2U &&
           (mode.width % 2U) == 0U &&
           (mode.height % 2U) == 0U;
  }

  std::vector<mode_t> hidpi_settings_modes_for_primary(const mode_t &primary_mode) {
    std::vector<mode_t> logical_modes;
    const auto append_unique = [&](const mode_t &candidate) {
      if (candidate.width == 0 || candidate.height == 0 ||
          candidate.width > DESCRIPTOR_MAX_PIXELS_WIDE ||
          candidate.height > DESCRIPTOR_MAX_PIXELS_HIGH ||
          candidate.refresh_rate < MIN_VIRTUAL_REFRESH ||
          candidate.refresh_rate > MAX_VIRTUAL_REFRESH) {
        return;
      }
      if (std::ranges::find(logical_modes, candidate) == logical_modes.end()) {
        logical_modes.push_back(candidate);
      }
    };

    const bool primary_hidpi = prefer_hidpi_for_mode(primary_mode);
    if (primary_hidpi) {
      append_unique(mode_t {primary_mode.width / 2U, primary_mode.height / 2U, primary_mode.refresh_rate});
    } else {
      append_unique(primary_mode);
    }

    // Register aspect-matched native scaled HiDPI logical presets at the primary refresh rate so
    // macOS System Settings -> Displays exposes familiar Retina scaling options.
    if (primary_mode.width > 0 && primary_mode.height > 0) {
      const double ratio = static_cast<double>(primary_mode.width) / static_cast<double>(primary_mode.height);
      const unsigned int refresh = primary_mode.refresh_rate;
      if (std::abs(ratio - (16.0 / 9.0)) < 0.03) {
        constexpr std::array<std::pair<unsigned int, unsigned int>, 8> presets_16_9 {{
          {1280, 720},
          {1504, 846},
          {1600, 900},
          {1920, 1080},
          {2304, 1296},
          {2560, 1440},
          {3008, 1692},
          {3840, 2160},
        }};
        for (const auto &[w, h] : presets_16_9) {
          append_unique(mode_t {w, h, refresh});
        }
      } else if (std::abs(ratio - (16.0 / 10.0)) < 0.03) {
        constexpr std::array<std::pair<unsigned int, unsigned int>, 5> presets_16_10 {{
          {1280, 800},
          {1440, 900},
          {1680, 1050},
          {1920, 1200},
          {2560, 1600},
        }};
        for (const auto &[w, h] : presets_16_10) {
          append_unique(mode_t {w, h, refresh});
        }
      } else if (ratio >= 2.25 && ratio <= 2.45) {
        constexpr std::array<std::pair<unsigned int, unsigned int>, 4> presets_21_9 {{
          {1720, 720},
          {2048, 858},
          {2580, 1080},
          {3440, 1440},
        }};
        for (const auto &[w, h] : presets_21_9) {
          append_unique(mode_t {w, h, refresh});
        }
      } else if (std::abs(ratio - (4.0 / 3.0)) < 0.04) {
        constexpr std::array<std::pair<unsigned int, unsigned int>, 4> presets_4_3 {{
          {1366, 1024},
          {1600, 1200},
          {2048, 1536},
          {2732, 2048},
        }};
        for (const auto &[w, h] : presets_4_3) {
          append_unique(mode_t {w, h, refresh});
        }
      } else if (primary_hidpi) {
        constexpr std::array<double, 2> custom_factors {1.2, 4.0 / 3.0};
        for (const double factor : custom_factors) {
          const auto scaled_w = static_cast<unsigned int>(std::llround((static_cast<double>(primary_mode.width) * 0.5) * factor)) & ~1U;
          const auto scaled_h = static_cast<unsigned int>(std::llround((static_cast<double>(primary_mode.height) * 0.5) * factor)) & ~1U;
          if (scaled_w >= MIN_VIRTUAL_WIDTH / 2U && scaled_h >= MIN_VIRTUAL_HEIGHT / 2U &&
              scaled_w * 2U <= DESCRIPTOR_MAX_PIXELS_WIDE && scaled_h * 2U <= DESCRIPTOR_MAX_PIXELS_HIGH) {
            append_unique(mode_t {scaled_w, scaled_h, refresh});
          }
        }
      }
    }

    if (primary_hidpi) {
      append_unique(primary_mode);
    }

    for (const auto &preset : ordered_modes_for_primary(primary_mode)) {
      if (prefer_hidpi_for_mode(preset)) {
        append_unique(mode_t {preset.width / 2U, preset.height / 2U, preset.refresh_rate});
      }
      append_unique(preset);
    }

    return logical_modes;
  }

  std::optional<std::size_t> select_matching_cg_mode(
    const std::vector<cg_mode_candidate_t> &candidates,
    const mode_t &target,
    bool prefer_hidpi
  ) {
    std::optional<std::size_t> best_index;
    unsigned int best_tier = 4U;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
      const auto &candidate = candidates[i];
      if (candidate.pixel_width != target.width ||
          candidate.pixel_height != target.height ||
          candidate.refresh_rate != target.refresh_rate) {
        continue;
      }
      const bool hidpi_match = candidate.is_hidpi() == prefer_hidpi;
      const unsigned int tier = (hidpi_match ? 0U : 2U) + (candidate.usable_for_desktop_gui ? 0U : 1U);
      if (tier < best_tier) {
        best_tier = tier;
        best_index = i;
        if (best_tier == 0U) {
          break;
        }
      }
    }
    return best_index;
  }

  bool mirrored_logical_size_matches_target(
    unsigned int logical_width,
    unsigned int logical_height,
    const mode_t &target,
    bool prefer_hidpi
  ) {
    if (logical_width == 0 || logical_height == 0) {
      return false;
    }
    if (prefer_hidpi && logical_width * 2U == target.width && logical_height * 2U == target.height) {
      return true;
    }
    return logical_width == target.width && logical_height == target.height;
  }

  status_t status() {
    status_t result;
    result.available = is_available();
    result.modes = supported_modes();

    std::lock_guard lock {state().mutex};
    if (state().display && state().display_id != 0) {
      result.enabled = true;
      result.display_id = state().display_id;
      const auto fallback_refresh = state().current_mode ? std::optional {state().current_mode->refresh_rate} : std::nullopt;
      if (const auto active = read_active_cg_mode(state().display_id, fallback_refresh, state().current_mode)) {
        result.current_mode = active->physical_mode;
      } else {
        result.current_mode = state().current_mode;
      }
    }
    return result;
  }

  std::optional<std::uint32_t> active_display_id() {
    std::lock_guard lock {state().mutex};
    if (!state().display || state().display_id == 0) {
      return std::nullopt;
    }
    return state().display_id;
  }

  std::optional<mode_t> active_mode_for_display(std::uint32_t display_id) {
    if (display_id == 0) {
      return std::nullopt;
    }
    std::lock_guard lock {state().mutex};
    if (!state().display || state().display_id != display_id) {
      return std::nullopt;
    }
    const auto fallback_refresh = state().current_mode ? std::optional {state().current_mode->refresh_rate} : std::nullopt;
    if (const auto active = read_active_cg_mode(display_id, fallback_refresh, state().current_mode)) {
      return active->physical_mode;
    }
    return state().current_mode;
  }

  bool enable(std::optional<mode_t> requested_mode) {
    const mode_t mode = requested_mode.value_or(DEFAULT_MODE);
    if (!valid_mode(mode)) {
      BOOST_LOG(warning) << "Rejected invalid macOS virtual display mode: "sv << mode.width << 'x' << mode.height << '@' << mode.refresh_rate;
      return false;
    }

    @autoreleasepool {
      const auto classes = load_classes();
      if (!classes.valid()) {
        BOOST_LOG(warning) << "CGVirtualDisplay runtime classes are unavailable on this macOS host."sv;
        return false;
      }

      std::lock_guard op_lock {state().op_mutex};
      std::uint32_t display_id {0};
      bool applied_settings = false;
      CGVirtualDisplay *failed_display = nil;
      {
        std::lock_guard lock {state().mutex};
        const auto required_modes = hidpi_settings_modes_for_primary(mode);

        if (state().display) {
          if (!settings_modes_already_registered(state().registered_settings_modes, required_modes)) {
            CGVirtualDisplaySettings *settings = build_settings(classes, required_modes);
            if (!settings) {
              return false;
            }
            const BOOL applied = [state().display applySettings:settings];
            [settings release];
            if (!applied) {
              BOOST_LOG(error) << "Failed to update macOS virtual display settings."sv;
              return false;
            }
            state().registered_settings_modes = required_modes;
            applied_settings = true;
          }
          state().current_mode = mode;
          display_id = state().display_id;
        } else {
          CGVirtualDisplaySettings *settings = build_settings(classes, required_modes);
          if (!settings) {
            return false;
          }
          if (!state().queue) {
            state().queue = dispatch_queue_create("com.sidelantern.virtual-display", DISPATCH_QUEUE_SERIAL);
          }
          const std::uint64_t expected_generation = ++state().generation;

          CGVirtualDisplayDescriptor *descriptor = [[classes.descriptor alloc] init];
          descriptor.name = @"SideLantern Virtual Display";
          descriptor.maxPixelsWide = DESCRIPTOR_MAX_PIXELS_WIDE;
          descriptor.maxPixelsHigh = DESCRIPTOR_MAX_PIXELS_HIGH;
          descriptor.sizeInMillimeters = CGSizeMake(597.0, 336.0);
          descriptor.serialNum = SERIAL_NUM;
          descriptor.productID = PRODUCT_ID;
          descriptor.vendorID = VENDOR_ID;
          descriptor.queue = state().queue;
          if ([descriptor respondsToSelector:@selector(setRedPrimary:)]) {
            descriptor.redPrimary = CGPointMake(0.64, 0.33);
            descriptor.greenPrimary = CGPointMake(0.30, 0.60);
            descriptor.bluePrimary = CGPointMake(0.15, 0.06);
            descriptor.whitePoint = CGPointMake(0.3127, 0.3290);
          }
          descriptor.terminationHandler = ^(id, id) {
            CGVirtualDisplay *terminated_display = nil;
            {
              std::lock_guard handler_lock {state().mutex};
              if (state().generation == expected_generation && state().display) {
                terminated_display = state().display;
                state().display = nil;
                state().display_id = 0;
                state().current_mode.reset();
                state().registered_settings_modes.clear();
              }
            }
            if (terminated_display) {
              @autoreleasepool {
                [terminated_display release];
              }
            }
          };

          CGVirtualDisplay *created = [[classes.display alloc] initWithDescriptor:descriptor];
          [descriptor release];
          if (!created) {
            [settings release];
            BOOST_LOG(error) << "Failed to instantiate macOS CGVirtualDisplay."sv;
            return false;
          }

          const BOOL applied = [created applySettings:settings];
          [settings release];
          if (!applied || created.displayID == 0) {
            failed_display = created;
            BOOST_LOG(error) << "Failed to apply initial settings to macOS CGVirtualDisplay."sv;
          } else {
            state().display = created;
            state().display_id = created.displayID;
            state().current_mode = mode;
            state().registered_settings_modes = required_modes;
            display_id = created.displayID;
            applied_settings = true;
          }
        }
      }
      if (failed_display) {
        [failed_display release];
        return false;
      }

      if (!wait_for_display_active(display_id)) {
        BOOST_LOG(error) << "Timed out waiting for macOS virtual display "sv << display_id << " to become active."sv;
        disable_locked();
        return false;
      }

      if (!apply_cg_display_mode(display_id, mode, applied_settings)) {
        BOOST_LOG(warning) << "Could not switch macOS virtual display "sv << display_id << " to "sv
                           << mode.width << 'x' << mode.height << '@' << mode.refresh_rate << "Hz."sv;
      }

      BOOST_LOG(info) << "macOS virtual display active (CGDirectDisplayID="sv << display_id << ", "sv
                      << mode.width << 'x' << mode.height << '@' << mode.refresh_rate << "Hz"sv
                      << (prefer_hidpi_for_mode(mode) ? ", HiDPI 2x)"sv : ", 1x)"sv);
      return true;
    }
  }

  bool update_mode(mode_t requested_mode) {
    if (!valid_mode(requested_mode)) {
      BOOST_LOG(warning) << "Rejected invalid macOS virtual display mode update: "sv
                         << requested_mode.width << 'x' << requested_mode.height << '@' << requested_mode.refresh_rate;
      return false;
    }

    @autoreleasepool {
      const auto classes = load_classes();
      if (!classes.valid()) {
        return false;
      }

      std::lock_guard op_lock {state().op_mutex};
      std::uint32_t display_id {0};
      bool applied_settings = false;
      {
        std::lock_guard lock {state().mutex};
        if (!state().display || state().display_id == 0) {
          return false;
        }
        const auto required_modes = hidpi_settings_modes_for_primary(requested_mode);
        if (!settings_modes_already_registered(state().registered_settings_modes, required_modes)) {
          CGVirtualDisplaySettings *settings = build_settings(classes, required_modes);
          if (!settings) {
            return false;
          }
          const BOOL applied = [state().display applySettings:settings];
          [settings release];
          if (!applied) {
            BOOST_LOG(warning) << "Failed to update active macOS virtual display settings."sv;
            return false;
          }
          state().registered_settings_modes = required_modes;
          applied_settings = true;
        }
        state().current_mode = requested_mode;
        display_id = state().display_id;
      }

      if (!wait_for_display_active(display_id)) {
        BOOST_LOG(warning) << "Timed out waiting for macOS virtual display "sv << display_id
                           << " to remain active after mode update."sv;
        return false;
      }

      if (!apply_cg_display_mode(display_id, requested_mode, applied_settings)) {
        BOOST_LOG(warning) << "Could not switch macOS virtual display "sv << display_id << " to "sv
                           << requested_mode.width << 'x' << requested_mode.height << '@' << requested_mode.refresh_rate << "Hz."sv;
      }

      BOOST_LOG(info) << "Updated macOS virtual display mode (CGDirectDisplayID="sv << display_id << ", "sv
                      << requested_mode.width << 'x' << requested_mode.height << '@' << requested_mode.refresh_rate << "Hz"sv
                      << (prefer_hidpi_for_mode(requested_mode) ? ", HiDPI 2x)"sv : ", 1x)"sv);
      return true;
    }
  }

  bool disable() {
    std::lock_guard op_lock {state().op_mutex};
    return disable_locked();
  }
}  // namespace platf::macos::virtual_display
