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
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// local includes
#include "src/logging.h"
#include "src/platform/macos/virtual_display.h"
#include "src/utility.h"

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
    constexpr unsigned int MAX_STREAM_WIDTH = 3840;
    constexpr unsigned int MAX_STREAM_HEIGHT = 2160;
    constexpr unsigned int MIN_VIRTUAL_REFRESH = 30;
    constexpr unsigned int MAX_VIRTUAL_REFRESH = 120;
    constexpr unsigned int DEFAULT_16_9_MAX_PIXELS_WIDE = 6016;
    constexpr unsigned int DEFAULT_16_9_MAX_PIXELS_HIGH = 3384;
    constexpr double DEFAULT_16_9_MM_WIDTH = 597.0;
    constexpr double DEFAULT_16_9_MM_HEIGHT = 336.0;
    constexpr double RETINA_TARGET_PPI = 218.0;
    constexpr double MM_PER_INCH = 25.4;
    constexpr double MIN_4K_CHICLET_WIDTH = 3840.0;
    constexpr double MIN_4K_CHICLET_HEIGHT = 2160.0;
    constexpr std::uint32_t VENDOR_ID = 0x534C;
    constexpr std::uint32_t PRODUCT_ID = 0x0001;
    constexpr std::uint32_t SERIAL_NUM = 0x0001;

    bool is_16_9_aspect(unsigned int width, unsigned int height) {
      if (width == 0 || height == 0) {
        return false;
      }
      const double ratio = static_cast<double>(width) / static_cast<double>(height);
      return std::abs(ratio - (16.0 / 9.0)) < 0.03;
    }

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

    /** @brief State for a single keyed SideLantern-owned macOS virtual display instance. */
    struct display_instance_t {
      CGVirtualDisplay *display {nil};  ///< Retained CGVirtualDisplay instance while active.
      std::uint32_t display_id {0};  ///< CoreGraphics ID of the active virtual display.
      std::optional<mode_t> current_mode;  ///< Last applied mode for fallback reporting.
      descriptor_profile_t descriptor_profile {};  ///< Descriptor profile currently attached to `display`.
      std::vector<mode_t> registered_settings_modes;  ///< Logical modes currently applied on `display`.
      bool registered_settings_hidpi {false};  ///< Whether currently applied settings enabled `hiDPI`.
      std::uint64_t generation {0};  ///< Monotonic generation protecting stale termination callbacks.
    };

    /** @brief Global state for all SideLantern-owned macOS virtual display instances. */
    struct manager_state_t {
      std::mutex op_mutex;  ///< Serializes public lifecycle transitions (`enable`, `update_mode`, `disable`).
      std::mutex mutex;  ///< Leaf mutex guarding state fields shared with WindowServer's `terminationHandler` and status queries.
      dispatch_queue_t queue {nullptr};  ///< Dedicated serial queue for WindowServer callbacks.
      std::unordered_map<std::string, display_instance_t> instances;  ///< Active and pending keyed virtual display instances.
    };

    /** @brief Build a human-readable descriptor product name for a virtual display instance key. */
    NSString *descriptor_name_for_key(std::string_view key) {
      if (key.empty()) {
        return @"SideLantern Virtual Display";
      }
      const std::string short_key {key.substr(0, std::min<std::size_t>(key.size(), 8))};
      const std::string label = "SideLantern Display (" + short_key + ")";
      return [NSString stringWithUTF8String:label.c_str()] ?: @"SideLantern Virtual Display";
    }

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

    bool valid_stream_mode(const mode_t &mode) {
      return mode.width >= MIN_VIRTUAL_WIDTH && mode.width <= MAX_STREAM_WIDTH &&
             mode.height >= MIN_VIRTUAL_HEIGHT && mode.height <= MAX_STREAM_HEIGHT &&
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
            .from_cg_mode = false,
          };
        }
        return active_cg_mode_t {
          .physical_mode = mode_t {logical_w, logical_h, refresh},
          .logical_width = logical_w,
          .logical_height = logical_h,
          .is_hidpi = false,
          .from_cg_mode = false,
        };
      }
      auto release_cg_mode = util::fail_guard([cg_mode] {
        CGDisplayModeRelease(cg_mode);
      });
      const auto logical_w = static_cast<unsigned int>(CGDisplayModeGetWidth(cg_mode));
      const auto logical_h = static_cast<unsigned int>(CGDisplayModeGetHeight(cg_mode));
      auto pixel_w = static_cast<unsigned int>(CGDisplayModeGetPixelWidth(cg_mode));
      auto pixel_h = static_cast<unsigned int>(CGDisplayModeGetPixelHeight(cg_mode));
      if (pixel_w == 0 || pixel_h == 0) {
        pixel_w = logical_w;
        pixel_h = logical_h;
      }
      const double raw_rate = CGDisplayModeGetRefreshRate(cg_mode);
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
        .from_cg_mode = true,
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

    CFDictionaryRef create_cg_mode_options() {
      const void *option_keys[] = {kCGDisplayShowDuplicateLowResolutionModes};
      const void *option_values[] = {kCFBooleanTrue};
      return CFDictionaryCreate(
        kCFAllocatorDefault,
        option_keys,
        option_values,
        1,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks
      );
    }

    bool has_enumerable_cg_modes(std::uint32_t display_id) {
      if (display_id == 0 || !CGDisplayIsActive(display_id)) {
        return false;
      }
      CFDictionaryRef mode_options = create_cg_mode_options();
      auto release_mode_options = util::fail_guard([mode_options] {
        if (mode_options) {
          CFRelease(mode_options);
        }
      });
      CFArrayRef modes_ref = CGDisplayCopyAllDisplayModes(display_id, mode_options);
      if (!modes_ref) {
        return false;
      }
      const bool non_empty = CFArrayGetCount(modes_ref) > 0;
      CFRelease(modes_ref);
      return non_empty;
    }

    CGVirtualDisplaySettings *build_settings(
      const runtime_classes_t &classes,
      const std::vector<mode_t> &logical_modes,
      bool enable_hidpi = true
    ) {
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
      // Enable native macOS Retina HiDPI scaling when requested so CGVirtualDisplayMode logical
      // entries expose crisp 2x backing modes (up to DESCRIPTOR_MAX_PIXELS_WIDE x
      // DESCRIPTOR_MAX_PIXELS_HIGH) alongside 1x LoDPI modes in CoreGraphics and System Settings.
      settings.hiDPI = enable_hidpi ? 1U : 0U;
      settings.modes = mode_list;
      [mode_list release];
      return settings;
    }

    /** @brief Outcome of updating settings on an already-active virtual display. */
    struct existing_display_update_result_t {
      bool ok {false};  ///< True when the existing display remains active and ready for mode application.
      std::uint32_t display_id {0};  ///< CoreGraphics display identifier.
      bool applied_settings {false};  ///< True when `[display applySettings:]` was invoked.
    };

    /**
     * @brief Update settings on an active keyed virtual display without holding `state().mutex` across CG IPC.
     *
     * Caller must hold `state().op_mutex` and must NOT hold `state().mutex`.
     *
     * @param classes Resolved Objective-C runtime classes.
     * @param key Instance key to update.
     * @param target_mode Target physical pixel mode.
     * @param force_apply_settings Force re-applying settings even when CG modes are enumerable.
     * @return Update result containing the active display ID and whether settings were re-applied.
     */
    existing_display_update_result_t update_existing_display_settings_locked(
      const runtime_classes_t &classes,
      const std::string &key,
      const mode_t &target_mode,
      bool force_apply_settings = false
    ) {
      CGVirtualDisplay *display = nil;
      std::uint32_t display_id = 0;
      std::uint64_t expected_generation = 0;
      descriptor_profile_t active_profile {};
      std::vector<mode_t> registered_modes;
      bool registered_hidpi = false;
      {
        std::lock_guard lock {state().mutex};
        const auto it = state().instances.find(key);
        if (it == state().instances.end() || !it->second.display || it->second.display_id == 0) {
          return {};
        }
        display = [it->second.display retain];
        display_id = it->second.display_id;
        expected_generation = it->second.generation;
        active_profile = it->second.descriptor_profile;
        registered_modes = it->second.registered_settings_modes;
        registered_hidpi = it->second.registered_settings_hidpi;
      }
      auto release_display = util::fail_guard([display] {
        if (display) {
          [display release];
        }
      });

      const bool is_mirrored = CGDisplayIsInMirrorSet(display_id) != 0;
      const bool cg_modes_enumerable = has_enumerable_cg_modes(display_id);
      const bool desired_hidpi = (!cg_modes_enumerable || force_apply_settings) ? prefer_hidpi_for_mode(target_mode) : true;
      auto required_modes = desired_hidpi ?
                              hidpi_settings_modes_for_primary(target_mode) :
                              ordered_modes_for_primary(target_mode);
      std::erase_if(required_modes, [&](const mode_t &candidate) {
        return candidate.width > active_profile.max_pixels_wide || candidate.height > active_profile.max_pixels_high;
      });
      if (required_modes.empty()) {
        const mode_t fallback_primary = (desired_hidpi && prefer_hidpi_for_mode(target_mode)) ?
                                          mode_t {target_mode.width / 2U, target_mode.height / 2U, target_mode.refresh_rate} :
                                          target_mode;
        if (fallback_primary.width <= active_profile.max_pixels_wide &&
            fallback_primary.height <= active_profile.max_pixels_high) {
          required_modes.push_back(fallback_primary);
        }
      }

      bool applied_settings = false;
      if (force_apply_settings ||
          should_reapply_settings(
            registered_modes,
            registered_hidpi,
            required_modes,
            desired_hidpi,
            is_mirrored,
            cg_modes_enumerable
          )) {
        CGVirtualDisplaySettings *settings = build_settings(classes, required_modes, desired_hidpi);
        if (!settings) {
          return {};
        }
        const BOOL applied = [display applySettings:settings];
        [settings release];
        if (!applied) {
          BOOST_LOG(warning) << "Failed to update active macOS virtual display settings."sv;
          return {};
        }
        applied_settings = true;
      }

      {
        std::lock_guard lock {state().mutex};
        const auto it = state().instances.find(key);
        if (it == state().instances.end() || it->second.generation != expected_generation || it->second.display != display) {
          return {};
        }
        if (applied_settings) {
          it->second.registered_settings_modes = required_modes;
          it->second.registered_settings_hidpi = desired_hidpi;
        }
        it->second.current_mode = target_mode;
      }

      return {
        .ok = true,
        .display_id = display_id,
        .applied_settings = applied_settings,
      };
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
        if (const auto current = read_active_cg_mode(display_id);
            current && active_cg_mode_matches_target(*current, target, prefer_hidpi)) {
          return true;
        }
      }

      CFDictionaryRef mode_options = create_cg_mode_options();
      auto release_mode_options = util::fail_guard([mode_options] {
        if (mode_options) {
          CFRelease(mode_options);
        }
      });

      const auto deadline = std::chrono::steady_clock::now() + 2s;
      bool mirrored_null_modes_observed = false;
      while (std::chrono::steady_clock::now() < deadline) {
        CFArrayRef modes_ref = CGDisplayCopyAllDisplayModes(display_id, mode_options);
        if (modes_ref) {
          mirrored_null_modes_observed = false;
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
                if (const auto active = read_active_cg_mode(display_id);
                    active && active_cg_mode_matches_target(*active, target, matched_is_hidpi)) {
                  confirmed = true;
                  break;
                }
                std::this_thread::sleep_for(25ms);
              }
              if (confirmed && after_settings_change) {
                std::this_thread::sleep_for(150ms);
                const auto settled = read_active_cg_mode(display_id);
                confirmed = settled && active_cg_mode_matches_target(*settled, target, matched_is_hidpi);
              }
              if (confirmed) {
                return true;
              }
              // WindowServer may have just finished applying applySettings: and reset the mode; retry.
              continue;
            }
            BOOST_LOG(warning) << "CGDisplaySetDisplayMode failed for virtual display "sv << display_id << ": "sv << err;
            return false;
          }
          CFRelease(modes_ref);
        } else if (CGDisplayIsActive(display_id) && CGDisplayIsInMirrorSet(display_id)) {
          // While mirrored on macOS 27.2.1+, CGDisplayCopyAllDisplayModes can return nullptr even
          // after applySettings: has taken effect. Give WindowServer a brief settle window once
          // logical dimensions match before accepting the mirrored fallback.
          const auto width = static_cast<unsigned int>(CGDisplayPixelsWide(display_id));
          const auto height = static_cast<unsigned int>(CGDisplayPixelsHigh(display_id));
          if (mirrored_logical_size_matches_target(width, height, target, prefer_hidpi)) {
            if (!after_settings_change || mirrored_null_modes_observed) {
              BOOST_LOG(debug) << "Mirrored virtual display "sv << display_id
                               << " reports matching logical dimensions "sv << width << 'x' << height
                               << " for target "sv << target.width << 'x' << target.height
                               << (prefer_hidpi ? " (HiDPI 2x)"sv : " (1x)"sv)
                               << " without explicit CGDisplayMode switch."sv;
              return true;
            }
            mirrored_null_modes_observed = true;
            std::this_thread::sleep_for(150ms);
            continue;
          }
        }
        std::this_thread::sleep_for(50ms);
      }
      // Final mirrored fallback after exhausting the CGDisplayCopyAllDisplayModes retry window.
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
     * @brief Tear down a single keyed virtual display and wait for WindowServer removal.
     *
     * Caller must hold `state().op_mutex` and must NOT hold `state().mutex`.
     *
     * @param key Instance key to destroy.
     * @return True after teardown completes.
     */
    bool disable_locked(const std::string &key) {
      std::uint32_t old_id = 0;
      CGVirtualDisplay *old_display = nil;
      {
        std::lock_guard lock {state().mutex};
        const auto it = state().instances.find(key);
        if (it != state().instances.end()) {
          ++it->second.generation;
          if (it->second.display) {
            old_id = it->second.display_id;
            old_display = it->second.display;
            it->second.display = nil;
            it->second.display_id = 0;
            it->second.current_mode.reset();
            it->second.descriptor_profile = {};
            it->second.registered_settings_modes.clear();
            it->second.registered_settings_hidpi = false;
          }
          state().instances.erase(it);
        }
      }

      if (old_display) {
        @autoreleasepool {
          [old_display release];
        }
        BOOST_LOG(info) << "Disabled macOS virtual display (key="sv << (key.empty() ? "default"sv : std::string_view {key})
                        << ", CGDirectDisplayID="sv << old_id << ")"sv;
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

  std::string instance_device_id(std::string_view key) {
    if (key.empty()) {
      return std::string {VIRTUAL_DISPLAY_ID};
    }
    return std::string {VIRTUAL_DISPLAY_ID_PREFIX} + std::string {key};
  }

  std::optional<std::string> parse_instance_key(std::string_view device_id) {
    if (device_id == VIRTUAL_DISPLAY_ID) {
      return std::string {};
    }
    if (device_id.starts_with(VIRTUAL_DISPLAY_ID_PREFIX)) {
      const auto suffix = device_id.substr(VIRTUAL_DISPLAY_ID_PREFIX.size());
      if (!suffix.empty()) {
        return std::string {suffix};
      }
    }
    return std::nullopt;
  }

  std::uint32_t serial_num_for_key(std::string_view key) {
    if (key.empty()) {
      return SERIAL_NUM;
    }
    // 32-bit FNV-1a hash keeps per-client serial numbers deterministic and distinct from the default 0x0001.
    std::uint32_t hash = 2166136261U;
    for (const unsigned char ch : key) {
      hash ^= ch;
      hash *= 16777619U;
    }
    if (hash == 0U || hash == SERIAL_NUM) {
      hash += 2U;
    }
    return hash;
  }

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
    if (scaled_width > static_cast<double>(MAX_STREAM_WIDTH) || scaled_height > static_cast<double>(MAX_STREAM_HEIGHT)) {
      const double scale = std::min(
        static_cast<double>(MAX_STREAM_WIDTH) / scaled_width,
        static_cast<double>(MAX_STREAM_HEIGHT) / scaled_height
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
    if (!valid_stream_mode(candidate)) {
      return std::nullopt;
    }
    return candidate;
  }

  mode_t resolve_extend_mode(int width, int height, int refresh_rate, std::optional<mode_t> preferred_mode) {
    if (const auto sanitized = sanitize_requested_mode(width, height, refresh_rate)) {
      return *sanitized;
    }
    if (preferred_mode && is_valid_backing_mode(*preferred_mode)) {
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

  descriptor_profile_t descriptor_profile_for_mode(const mode_t &primary_mode) {
    if (primary_mode.width == 0 || primary_mode.height == 0) {
      return {
        .max_pixels_wide = DEFAULT_16_9_MAX_PIXELS_WIDE,
        .max_pixels_high = DEFAULT_16_9_MAX_PIXELS_HIGH,
        .size_mm_width = DEFAULT_16_9_MM_WIDTH,
        .size_mm_height = DEFAULT_16_9_MM_HEIGHT,
      };
    }

    if (is_16_9_aspect(primary_mode.width, primary_mode.height)) {
      if (primary_mode.width <= DEFAULT_16_9_MAX_PIXELS_WIDE &&
          primary_mode.height <= DEFAULT_16_9_MAX_PIXELS_HIGH) {
        return {
          .max_pixels_wide = DEFAULT_16_9_MAX_PIXELS_WIDE,
          .max_pixels_high = DEFAULT_16_9_MAX_PIXELS_HIGH,
          .size_mm_width = DEFAULT_16_9_MM_WIDTH,
          .size_mm_height = DEFAULT_16_9_MM_HEIGHT,
        };
      }
      return {
        .max_pixels_wide = std::min(primary_mode.width, DESCRIPTOR_MAX_PIXELS_WIDE) & ~3U,
        .max_pixels_high = std::min(primary_mode.height, DESCRIPTOR_MAX_PIXELS_HIGH) & ~3U,
        .size_mm_width = DEFAULT_16_9_MM_WIDTH,
        .size_mm_height = DEFAULT_16_9_MM_HEIGHT,
      };
    }

    const double w = static_cast<double>(primary_mode.width);
    const double h = static_cast<double>(primary_mode.height);
    const double max_fit = std::min(
      static_cast<double>(DESCRIPTOR_MAX_PIXELS_WIDE) / w,
      static_cast<double>(DESCRIPTOR_MAX_PIXELS_HIGH) / h
    );
    const double needed_4k = std::max(MIN_4K_CHICLET_WIDTH / w, MIN_4K_CHICLET_HEIGHT / h);
    // macOS MonitorPanel requires native panel backing pixels >= 3840x2160 (`is4K`) and Retina
    // physical DPI (`isHiDPI`) to render visual scaling tiles ("Larger Text ... More Space")
    // instead of a resolution list in System Settings -> Displays.
    const double desc_scale = std::min(max_fit, std::max(2.0, needed_4k));
    const unsigned int min_w = std::min(primary_mode.width, DESCRIPTOR_MAX_PIXELS_WIDE);
    const unsigned int min_h = std::min(primary_mode.height, DESCRIPTOR_MAX_PIXELS_HIGH);
    const unsigned int max_w = std::clamp(
      static_cast<unsigned int>(std::floor(w * desc_scale)) & ~3U,
      min_w,
      DESCRIPTOR_MAX_PIXELS_WIDE
    );
    const unsigned int max_h = std::clamp(
      static_cast<unsigned int>(std::floor(h * desc_scale)) & ~3U,
      min_h,
      DESCRIPTOR_MAX_PIXELS_HIGH
    );

    if (prefer_hidpi_for_mode(primary_mode)) {
      return {
        .max_pixels_wide = max_w,
        .max_pixels_high = max_h,
        .size_mm_width = (w / RETINA_TARGET_PPI) * MM_PER_INCH,
        .size_mm_height = (h / RETINA_TARGET_PPI) * MM_PER_INCH,
      };
    }

    const double ratio = w / h;
    return {
      .max_pixels_wide = max_w,
      .max_pixels_high = max_h,
      .size_mm_width = DEFAULT_16_9_MM_WIDTH,
      .size_mm_height = DEFAULT_16_9_MM_WIDTH / ratio,
    };
  }

  bool should_recreate_descriptor(
    const descriptor_profile_t &current_profile,
    const mode_t &target_mode,
    bool is_mirrored
  ) {
    if (is_mirrored) {
      return false;
    }
    return current_profile != descriptor_profile_for_mode(target_mode);
  }

  std::vector<mode_t> hidpi_settings_modes_for_primary(const mode_t &primary_mode) {
    std::vector<mode_t> logical_modes;
    const auto profile = descriptor_profile_for_mode(primary_mode);
    const auto append_unique = [&](const mode_t &candidate) {
      if (candidate.width == 0 || candidate.height == 0 ||
          candidate.width > profile.max_pixels_wide ||
          candidate.height > profile.max_pixels_high ||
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

    if (primary_mode.width == 0 || primary_mode.height == 0) {
      return logical_modes;
    }

    // Include companion standard refresh rates (60Hz / 120Hz) so refresh-rate transitions stay
    // in-place without rebuilding CGVirtualDisplaySettings.
    std::vector<unsigned int> refresh_rates;
    refresh_rates.push_back(primary_mode.refresh_rate);
    if (primary_mode.refresh_rate != 60U) {
      refresh_rates.push_back(60U);
    }
    if (primary_mode.refresh_rate != 120U) {
      refresh_rates.push_back(120U);
    }

    if (is_16_9_aspect(primary_mode.width, primary_mode.height)) {
      // Apple-native 16:9 4K/5K/6K scaling ladder without foreign aspect ratios.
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
      for (const unsigned int refresh : refresh_rates) {
        for (const auto &[w, h] : presets_16_9) {
          append_unique(mode_t {w, h, refresh});
        }
      }
      return logical_modes;
    }

    // Build a clean 5-tier same-aspect HiDPI ladder spanning [base .. top] where `top = maxPixels / 2`
    // so every visual scaling tile in System Settings -> Displays is crisp 2x HiDPI and matches the
    // active client's aspect ratio without foreign-aspect pollution.
    const unsigned int top_w = profile.max_pixels_wide / 2U;
    const unsigned int top_h = profile.max_pixels_high / 2U;
    if (primary_hidpi) {
      const unsigned int base_w = primary_mode.width / 2U;
      const unsigned int base_h = primary_mode.height / 2U;
      std::vector<std::pair<unsigned int, unsigned int>> tiers;
      const auto append_tier = [&](unsigned int lw, unsigned int lh) {
        if (lw == 0 || lh == 0 || lw * 2U > profile.max_pixels_wide || lh * 2U > profile.max_pixels_high) {
          return;
        }
        if (std::ranges::find(tiers, std::pair {lw, lh}) == tiers.end()) {
          tiers.emplace_back(lw, lh);
        }
      };

      append_tier(base_w, base_h);
      const double span = base_w > 0 ? static_cast<double>(top_w) / static_cast<double>(base_w) : 1.0;
      if (span >= 1.9) {
        constexpr std::array<double, 3> tier_factors {1.15, 4.0 / 3.0, 1.56};
        for (const double factor : tier_factors) {
          const auto lw = static_cast<unsigned int>(std::llround(static_cast<double>(base_w) * factor)) & ~1U;
          const auto lh = static_cast<unsigned int>(std::llround(static_cast<double>(base_h) * factor)) & ~1U;
          if (lw > base_w && lw < top_w && lh > base_h && lh < top_h) {
            append_tier(lw, lh);
          }
        }
      } else if (span > 1.05) {
        for (int k = 1; k <= 3; ++k) {
          const double factor = std::pow(span, static_cast<double>(k) / 4.0);
          const auto lw = static_cast<unsigned int>(std::llround(static_cast<double>(base_w) * factor)) & ~1U;
          const auto lh = static_cast<unsigned int>(std::llround(static_cast<double>(base_h) * factor)) & ~1U;
          if (lw > base_w && lw < top_w && lh > base_h && lh < top_h) {
            append_tier(lw, lh);
          }
        }
      }
      append_tier(top_w, top_h);

      for (const unsigned int refresh : refresh_rates) {
        for (const auto &[w, h] : tiers) {
          append_unique(mode_t {w, h, refresh});
        }
      }
      return logical_modes;
    }

    // Non-16:9 LoDPI mode (e.g. 1920x1200): register primary and same-aspect scaled entries.
    for (const unsigned int refresh : refresh_rates) {
      append_unique(mode_t {primary_mode.width, primary_mode.height, refresh});
      if (top_w != primary_mode.width || top_h != primary_mode.height) {
        append_unique(mode_t {top_w, top_h, refresh});
      }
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

  bool is_valid_backing_mode(const mode_t &mode) {
    return mode.width >= MIN_VIRTUAL_WIDTH && mode.width <= DESCRIPTOR_MAX_PIXELS_WIDE &&
           mode.height >= MIN_VIRTUAL_HEIGHT && mode.height <= DESCRIPTOR_MAX_PIXELS_HIGH &&
           (mode.width % 2U) == 0U && (mode.height % 2U) == 0U &&
           mode.refresh_rate >= MIN_VIRTUAL_REFRESH && mode.refresh_rate <= MAX_VIRTUAL_REFRESH;
  }

  bool active_cg_mode_matches_target(
    const active_cg_mode_t &active,
    const mode_t &target,
    bool expected_hidpi
  ) {
    return active.from_cg_mode &&
           active.physical_mode == target &&
           active.is_hidpi == expected_hidpi;
  }

  bool should_reapply_settings(
    const std::vector<mode_t> &registered_modes,
    bool registered_hidpi,
    const std::vector<mode_t> &required_modes,
    bool desired_hidpi,
    bool /*is_mirrored*/,
    bool cg_modes_enumerable
  ) {
    if (!cg_modes_enumerable) {
      return true;
    }
    if (registered_hidpi != desired_hidpi) {
      return true;
    }
    return !settings_modes_already_registered(registered_modes, required_modes);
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
    return status(DEFAULT_INSTANCE_KEY);
  }

  status_t status(std::string_view key) {
    status_t result;
    result.available = is_available();
    result.modes = supported_modes();

    std::uint32_t display_id = 0;
    std::optional<mode_t> cached_mode;
    {
      std::lock_guard lock {state().mutex};
      const auto it = state().instances.find(std::string {key});
      if (it != state().instances.end() && it->second.display && it->second.display_id != 0) {
        display_id = it->second.display_id;
        cached_mode = it->second.current_mode;
      }
    }

    if (display_id != 0) {
      result.enabled = true;
      result.display_id = display_id;
      const auto fallback_refresh = cached_mode ? std::optional {cached_mode->refresh_rate} : std::nullopt;
      if (const auto active = read_active_cg_mode(display_id, fallback_refresh, cached_mode)) {
        result.current_mode = active->physical_mode;
      } else {
        result.current_mode = cached_mode;
      }
    }
    return result;
  }

  std::optional<std::uint32_t> active_display_id() {
    return active_display_id(DEFAULT_INSTANCE_KEY);
  }

  std::optional<std::uint32_t> active_display_id(std::string_view key) {
    std::lock_guard lock {state().mutex};
    const auto it = state().instances.find(std::string {key});
    if (it == state().instances.end() || !it->second.display || it->second.display_id == 0) {
      return std::nullopt;
    }
    return it->second.display_id;
  }

  std::vector<std::pair<std::string, std::uint32_t>> active_display_ids() {
    std::vector<std::pair<std::string, std::uint32_t>> result;
    std::lock_guard lock {state().mutex};
    result.reserve(state().instances.size());
    for (const auto &[key, inst] : state().instances) {
      if (inst.display && inst.display_id != 0) {
        result.emplace_back(instance_device_id(key), inst.display_id);
      }
    }
    return result;
  }

  std::optional<mode_t> active_mode_for_display(std::uint32_t display_id) {
    if (display_id == 0) {
      return std::nullopt;
    }
    std::optional<mode_t> cached_mode;
    bool found = false;
    {
      std::lock_guard lock {state().mutex};
      for (const auto &[_, inst] : state().instances) {
        if (inst.display && inst.display_id == display_id) {
          cached_mode = inst.current_mode;
          found = true;
          break;
        }
      }
    }
    if (!found) {
      return std::nullopt;
    }
    const auto fallback_refresh = cached_mode ? std::optional {cached_mode->refresh_rate} : std::nullopt;
    if (const auto active = read_active_cg_mode(display_id, fallback_refresh, cached_mode)) {
      return active->physical_mode;
    }
    return cached_mode;
  }

  bool enable(std::optional<mode_t> requested_mode) {
    return enable(DEFAULT_INSTANCE_KEY, requested_mode);
  }

  bool enable(std::string_view key_view, std::optional<mode_t> requested_mode) {
    const mode_t mode = requested_mode.value_or(DEFAULT_MODE);
    if (!is_valid_backing_mode(mode)) {
      BOOST_LOG(warning) << "Rejected invalid macOS virtual display mode: "sv << mode.width << 'x' << mode.height << '@' << mode.refresh_rate;
      return false;
    }

    const std::string key {key_view};
    @autoreleasepool {
      const auto classes = load_classes();
      if (!classes.valid()) {
        BOOST_LOG(warning) << "CGVirtualDisplay runtime classes are unavailable on this macOS host."sv;
        return false;
      }

      std::lock_guard op_lock {state().op_mutex};
      std::uint32_t display_id {0};
      bool applied_settings = false;
      bool has_existing_display = false;
      descriptor_profile_t existing_profile {};
      {
        std::lock_guard lock {state().mutex};
        const auto it = state().instances.find(key);
        if (it != state().instances.end() && it->second.display != nil && it->second.display_id != 0) {
          has_existing_display = true;
          display_id = it->second.display_id;
          existing_profile = it->second.descriptor_profile;
        }
      }

      if (has_existing_display) {
        const bool is_mirrored = CGDisplayIsInMirrorSet(display_id) != 0;
        if (should_recreate_descriptor(existing_profile, mode, is_mirrored)) {
          BOOST_LOG(info) << "Recreating macOS virtual display descriptor for aspect-matched mode "sv
                          << mode.width << 'x' << mode.height << '@' << mode.refresh_rate << "Hz."sv;
          disable_locked(key);
          has_existing_display = false;
          display_id = 0;
        }
      }

      if (has_existing_display) {
        const auto updated = update_existing_display_settings_locked(classes, key, mode);
        if (!updated.ok) {
          return false;
        }
        display_id = updated.display_id;
        applied_settings = updated.applied_settings;
      } else {
        const auto profile = descriptor_profile_for_mode(mode);
        const auto required_modes = hidpi_settings_modes_for_primary(mode);
        CGVirtualDisplaySettings *settings = build_settings(classes, required_modes, true);
        if (!settings) {
          return false;
        }
        auto release_settings = util::fail_guard([settings] {
          [settings release];
        });

        dispatch_queue_t queue = nullptr;
        std::uint64_t expected_generation = 0;
        {
          std::lock_guard lock {state().mutex};
          if (!state().queue) {
            state().queue = dispatch_queue_create("com.sidelantern.virtual-display", DISPATCH_QUEUE_SERIAL);
          }
          queue = state().queue;
          expected_generation = ++state().instances[key].generation;
        }

        CGVirtualDisplayDescriptor *descriptor = [[classes.descriptor alloc] init];
        descriptor.name = descriptor_name_for_key(key);
        descriptor.maxPixelsWide = profile.max_pixels_wide;
        descriptor.maxPixelsHigh = profile.max_pixels_high;
        descriptor.sizeInMillimeters = CGSizeMake(profile.size_mm_width, profile.size_mm_height);
        descriptor.serialNum = serial_num_for_key(key);
        descriptor.productID = PRODUCT_ID;
        descriptor.vendorID = VENDOR_ID;
        descriptor.queue = queue;
        if ([descriptor respondsToSelector:@selector(setRedPrimary:)]) {
          descriptor.redPrimary = CGPointMake(0.64, 0.33);
          descriptor.greenPrimary = CGPointMake(0.30, 0.60);
          descriptor.bluePrimary = CGPointMake(0.15, 0.06);
          descriptor.whitePoint = CGPointMake(0.3127, 0.3290);
        }
        const std::string captured_key = key;
        descriptor.terminationHandler = ^(id, id) {
          CGVirtualDisplay *terminated_display = nil;
          {
            std::lock_guard handler_lock {state().mutex};
            const auto it = state().instances.find(captured_key);
            if (it != state().instances.end() && it->second.generation == expected_generation) {
              ++it->second.generation;
              if (it->second.display) {
                terminated_display = it->second.display;
                it->second.display = nil;
                it->second.display_id = 0;
                it->second.current_mode.reset();
                it->second.descriptor_profile = {};
                it->second.registered_settings_modes.clear();
                it->second.registered_settings_hidpi = false;
              }
              state().instances.erase(it);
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
          {
            std::lock_guard lock {state().mutex};
            if (const auto it = state().instances.find(key);
                it != state().instances.end() && it->second.generation == expected_generation && !it->second.display) {
              state().instances.erase(it);
            }
          }
          BOOST_LOG(error) << "Failed to instantiate macOS CGVirtualDisplay."sv;
          return false;
        }

        const BOOL applied = [created applySettings:settings];
        if (!applied || created.displayID == 0) {
          [created release];
          {
            std::lock_guard lock {state().mutex};
            if (const auto it = state().instances.find(key);
                it != state().instances.end() && it->second.generation == expected_generation && !it->second.display) {
              state().instances.erase(it);
            }
          }
          BOOST_LOG(error) << "Failed to apply initial settings to macOS CGVirtualDisplay."sv;
          return false;
        }

        bool published = false;
        {
          std::lock_guard lock {state().mutex};
          const auto it = state().instances.find(key);
          if (it != state().instances.end() && it->second.generation == expected_generation) {
            it->second.display = created;
            it->second.display_id = created.displayID;
            it->second.current_mode = mode;
            it->second.descriptor_profile = profile;
            it->second.registered_settings_modes = required_modes;
            it->second.registered_settings_hidpi = true;
            display_id = created.displayID;
            applied_settings = true;
            published = true;
          }
        }
        if (!published) {
          [created release];
          BOOST_LOG(warning) << "macOS CGVirtualDisplay terminated during initialization."sv;
          return false;
        }
      }

      if (!wait_for_display_active(display_id)) {
        BOOST_LOG(error) << "Timed out waiting for macOS virtual display "sv << display_id << " to become active."sv;
        disable_locked(key);
        return false;
      }

      if (!apply_cg_display_mode(display_id, mode, applied_settings)) {
        bool switched = false;
        if (has_existing_display && !applied_settings) {
          const auto forced = update_existing_display_settings_locked(classes, key, mode, true);
          if (forced.ok && wait_for_display_active(forced.display_id)) {
            display_id = forced.display_id;
            switched = apply_cg_display_mode(display_id, mode, forced.applied_settings);
          }
        }
        if (!switched) {
          BOOST_LOG(warning) << "Could not switch macOS virtual display "sv << display_id << " to "sv
                             << mode.width << 'x' << mode.height << '@' << mode.refresh_rate << "Hz."sv;
        }
      }

      BOOST_LOG(info) << "macOS virtual display active (key="sv << (key.empty() ? "default"sv : std::string_view {key})
                      << ", CGDirectDisplayID="sv << display_id << ", "sv
                      << mode.width << 'x' << mode.height << '@' << mode.refresh_rate << "Hz"sv
                      << (prefer_hidpi_for_mode(mode) ? ", HiDPI 2x)"sv : ", 1x)"sv);
      return true;
    }
  }

  bool update_mode(mode_t requested_mode) {
    return update_mode(DEFAULT_INSTANCE_KEY, requested_mode);
  }

  bool update_mode(std::string_view key_view, mode_t requested_mode) {
    if (!is_valid_backing_mode(requested_mode)) {
      BOOST_LOG(warning) << "Rejected invalid macOS virtual display mode update: "sv
                         << requested_mode.width << 'x' << requested_mode.height << '@' << requested_mode.refresh_rate;
      return false;
    }

    const std::string key {key_view};
    @autoreleasepool {
      const auto classes = load_classes();
      if (!classes.valid()) {
        return false;
      }

      std::lock_guard op_lock {state().op_mutex};
      const auto updated = update_existing_display_settings_locked(classes, key, requested_mode);
      if (!updated.ok) {
        return false;
      }

      if (!wait_for_display_active(updated.display_id)) {
        BOOST_LOG(warning) << "Timed out waiting for macOS virtual display "sv << updated.display_id
                           << " to remain active after mode update."sv;
        return false;
      }

      if (!apply_cg_display_mode(updated.display_id, requested_mode, updated.applied_settings)) {
        bool switched = false;
        if (!updated.applied_settings) {
          const auto forced = update_existing_display_settings_locked(classes, key, requested_mode, true);
          if (forced.ok && wait_for_display_active(forced.display_id)) {
            switched = apply_cg_display_mode(forced.display_id, requested_mode, forced.applied_settings);
          }
        }
        if (!switched) {
          BOOST_LOG(warning) << "Could not switch macOS virtual display "sv << updated.display_id << " to "sv
                             << requested_mode.width << 'x' << requested_mode.height << '@' << requested_mode.refresh_rate << "Hz."sv;
        }
      }

      BOOST_LOG(info) << "Updated macOS virtual display mode (key="sv << (key.empty() ? "default"sv : std::string_view {key})
                      << ", CGDirectDisplayID="sv << updated.display_id << ", "sv
                      << requested_mode.width << 'x' << requested_mode.height << '@' << requested_mode.refresh_rate << "Hz"sv
                      << (prefer_hidpi_for_mode(requested_mode) ? ", HiDPI 2x)"sv : ", 1x)"sv);
      return true;
    }
  }

  bool disable() {
    return disable(DEFAULT_INSTANCE_KEY);
  }

  bool disable(std::string_view key) {
    std::lock_guard op_lock {state().op_mutex};
    return disable_locked(std::string {key});
  }

  bool disable_all() {
    std::lock_guard op_lock {state().op_mutex};
    std::vector<std::string> keys;
    {
      std::lock_guard lock {state().mutex};
      keys.reserve(state().instances.size());
      for (const auto &[key, _] : state().instances) {
        keys.push_back(key);
      }
    }
    for (const auto &key : keys) {
      disable_locked(key);
    }
    return true;
  }
}  // namespace platf::macos::virtual_display
