/**
 * @file src/platform/macos/av_img_t.h
 * @brief Declarations for AV image types on macOS.
 */
#pragma once

// standard includes
#include <cstddef>
#include <cstdint>
#include <utility>

// platform includes
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>

// local includes
#include "src/platform/common.h"

namespace platf {
  /**
   * @brief CoreMedia sample buffer retained by an AV image wrapper.
   */
  struct av_sample_buf_t {
    CMSampleBufferRef buf;  ///< Retained CoreMedia sample buffer.

    /**
     * @brief Retain a CoreMedia sample buffer for captured-image lifetime.
     *
     * @param buf Sample buffer received from AVFoundation.
     */
    explicit av_sample_buf_t(CMSampleBufferRef buf):
        buf((CMSampleBufferRef) CFRetain(buf)) {
    }

    ~av_sample_buf_t() {
      if (buf != nullptr) {
        CFRelease(buf);
      }
    }
  };

  /**
   * @brief CoreVideo pixel buffer wrapper with lazy read-only CPU locking.
   *
   * Zero-copy hardware paths (such as VideoToolbox encoding) pass `cv_pixel_buffer()`
   * directly without locking CPU memory. Callers that read pixels on the CPU trigger
   * `CVPixelBufferLockBaseAddress(..., kCVPixelBufferLock_ReadOnly)` on first access
   * through `lock_readonly()`, `data()`, or `row_pitch()`, and the lock is released
   * on destruction or move-assignment only when it was acquired.
   */
  struct av_pixel_buf_t {
    CVPixelBufferRef buf = nullptr;  ///< Pixel buffer extracted from the sample buffer.

    /**
     * @brief Wrap a sample buffer's pixel buffer without acquiring a CPU lock.
     *
     * @param sb Sample buffer that owns the image data.
     */
    explicit av_pixel_buf_t(CMSampleBufferRef sb):
        buf(sb ? CMSampleBufferGetImageBuffer(sb) : nullptr) {
    }

    av_pixel_buf_t(const av_pixel_buf_t &) = delete;
    av_pixel_buf_t &operator=(const av_pixel_buf_t &) = delete;

    /**
     * @brief Move-construct a pixel buffer wrapper, transferring any active CPU lock.
     *
     * @param other Source wrapper to move from.
     */
    av_pixel_buf_t(av_pixel_buf_t &&other) noexcept:
        buf(std::exchange(other.buf, nullptr)),
        locked_(std::exchange(other.locked_, false)) {
    }

    /**
     * @brief Move-assign a pixel buffer wrapper, unlocking the previous buffer only if locked.
     *
     * @param other Source wrapper to move from.
     * @return Reference to this wrapper.
     */
    av_pixel_buf_t &operator=(av_pixel_buf_t &&other) noexcept {
      if (this != &other) {
        unlock_if_needed();
        buf = std::exchange(other.buf, nullptr);
        locked_ = std::exchange(other.locked_, false);
      }
      return *this;
    }

    /**
     * @brief Return the underlying CoreVideo pixel buffer without locking CPU memory.
     *
     * @return Underlying pixel buffer handle, or null if unavailable.
     */
    [[nodiscard]] CVPixelBufferRef cv_pixel_buffer() const {
      return buf;
    }

    /**
     * @brief Report whether this wrapper currently holds a read-only CPU lock.
     *
     * @return True when `CVPixelBufferLockBaseAddress` succeeded on `buf` and has not been unlocked.
     */
    [[nodiscard]] bool is_locked() const {
      return locked_;
    }

    /**
     * @brief Acquire a read-only CPU lock lazily if not already held.
     *
     * @return True when `buf` is locked for read-only CPU access.
     */
    bool lock_readonly() const {
      if (buf == nullptr) {
        return false;
      }
      if (locked_) {
        return true;
      }
      if (CVPixelBufferLockBaseAddress(buf, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        return false;
      }
      locked_ = true;
      return true;
    }

    /**
     * @brief Lazily lock and return the base address of the CoreVideo pixel buffer.
     *
     * @return Pointer to the first byte of image data, or null when locking fails.
     */
    [[nodiscard]] uint8_t *data() const {
      if (!lock_readonly()) {
        return nullptr;
      }
      return static_cast<uint8_t *>(CVPixelBufferGetBaseAddress(buf));
    }

    /**
     * @brief Lazily lock and return the row stride in bytes of the primary plane.
     *
     * @return Bytes per row (plane 0 for planar buffers), or 0 when locking fails.
     */
    [[nodiscard]] std::size_t row_pitch() const {
      if (!lock_readonly()) {
        return 0;
      }
      return CVPixelBufferIsPlanar(buf) ?
               CVPixelBufferGetBytesPerRowOfPlane(buf, 0) :
               CVPixelBufferGetBytesPerRow(buf);
    }

    /**
     * @brief Unlock the CoreVideo pixel buffer if a read-only lock was acquired.
     */
    ~av_pixel_buf_t() {
      unlock_if_needed();
    }

  private:
    mutable bool locked_ = false;  ///< Whether this wrapper holds an active read-only base-address lock.

    /**
     * @brief Release the read-only CPU lock if this wrapper acquired it.
     */
    void unlock_if_needed() {
      if (locked_ && buf != nullptr) {
        CVPixelBufferUnlockBaseAddress(buf, kCVPixelBufferLock_ReadOnly);
        locked_ = false;
      }
    }
  };

  /**
   * @brief Captured macOS image backed by an AV sample buffer.
   */
  struct av_img_t: img_t {
    std::shared_ptr<av_sample_buf_t> sample_buffer;  ///< Retained AVFoundation sample buffer for the captured frame.
    std::shared_ptr<av_pixel_buf_t> pixel_buffer;  ///< Retained CoreVideo pixel buffer extracted from the sample.
  };

  /**
   * @brief Temporary retain wrapper used while AV image data is borrowed.
   */
  struct temp_retain_av_img_t {
    std::shared_ptr<av_sample_buf_t> sample_buffer;  ///< Sample buffer kept alive while `data` is borrowed.
    std::shared_ptr<av_pixel_buf_t> pixel_buffer;  ///< Pixel buffer kept locked while `data` is borrowed.
    uint8_t *data;  ///< Pointer to the locked pixel buffer bytes.

    /**
     * @brief Construct a temporary AV image retain wrapper.
     *
     * @param sb Sample buffer to retain.
     * @param pb Pixel buffer to retain.
     * @param dt Image data pointer.
     */
    temp_retain_av_img_t(
      std::shared_ptr<av_sample_buf_t> sb,
      std::shared_ptr<av_pixel_buf_t> pb,
      uint8_t *dt
    ):
        sample_buffer(std::move(sb)),
        pixel_buffer(std::move(pb)),
        data(dt) {
    }
  };
}  // namespace platf
