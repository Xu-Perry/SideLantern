//! Cover image validation, PNG dimension inspection, and pure-Rust downscaling (`<= 1280px`).
//!
//! Mirrors `desktop/lib/cover-image.cjs` without shelling out to `sips` or PowerShell.

use image::imageops::FilterType;
use image::ImageFormat;
use sha2::{Digest, Sha256};
use std::fs::{self, File};
use std::io::Read;
use std::path::{Path, PathBuf};

/// PNG magic signature bytes.
pub const PNG_SIGNATURE: &[u8] = &[0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];
/// Maximum edge length (pixels) for cover images served to clients.
pub const MAX_COVER_EDGE_PX: u32 = 1280;
/// Maximum byte size to reuse an existing PNG directly without re-encoding.
pub const MAX_DIRECT_PNG_BYTES: u64 = 1_572_864;
/// Maximum source cover image size before conversion (32 MiB).
pub const MAX_SOURCE_BYTES: u64 = 32 * 1024 * 1024;
const CONVERTIBLE_EXTENSIONS: &[&str] = &["jpg", "jpeg", "bmp", "gif"];

/// Returns `true` when `header` starts with the 8-byte PNG signature.
pub fn is_png_header(header: &[u8]) -> bool {
    header.len() >= PNG_SIGNATURE.len() && &header[..PNG_SIGNATURE.len()] == PNG_SIGNATURE
}

/// Parses positive width and height from a PNG file's leading 24 IHDR bytes.
pub fn read_png_dimensions(header: &[u8]) -> Option<(u32, u32)> {
    if !is_png_header(header) || header.len() < 24 {
        return None;
    }
    let ihdr_len = u32::from_be_bytes([header[8], header[9], header[10], header[11]]);
    if ihdr_len != 13 || &header[12..16] != b"IHDR" {
        return None;
    }
    let width = u32::from_be_bytes([header[16], header[17], header[18], header[19]]);
    let height = u32::from_be_bytes([header[20], header[21], header[22], header[23]]);
    (width > 0 && height > 0).then_some((width, height))
}

fn read_header(path: &Path, len: usize) -> Result<Vec<u8>, std::io::Error> {
    let mut file = File::open(path)?;
    let mut buf = vec![0u8; len];
    let n = file.read(&mut buf)?;
    buf.truncate(n);
    Ok(buf)
}

/// Converts/downscales `source` into a PNG at `destination` with longest edge `<= max_edge_px`.
pub fn convert_to_png(source: &Path, destination: &Path, max_edge_px: u32) -> Result<(), String> {
    let img = image::open(source)
        .map_err(|_| "无法把所选图片转换为 PNG。".to_owned())?;
    let limit = max_edge_px.max(1);
    let output = if img.width() > limit || img.height() > limit {
        img.resize(limit, limit, FilterType::CatmullRom)
    } else {
        img
    };
    output
        .save_with_format(destination, ImageFormat::Png)
        .map_err(|_| "无法把所选图片转换为 PNG。".to_owned())
}

/// Ensures `file` resolves to a valid PNG within size/dimension limits.
///
/// Small valid PNGs are returned in-place; oversized PNGs and JPG/BMP/GIF inputs
/// are converted into `covers_directory` using a content-addressed filename.
pub fn ensure_png_cover(
    file: &Path,
    covers_directory: &Path,
    max_bytes: u64,
    max_edge_px: u32,
    max_direct_png_bytes: u64,
) -> Result<PathBuf, String> {
    let source = fs::canonicalize(file).map_err(|err| {
        if err.kind() == std::io::ErrorKind::NotFound {
            "找不到所选封面图片。".to_owned()
        } else {
            format!("无法读取所选封面图片：{err}")
        }
    })?;
    let header = read_header(&source, 24).map_err(|err| {
        if err.kind() == std::io::ErrorKind::NotFound {
            "找不到所选封面图片。".to_owned()
        } else {
            format!("无法读取所选封面图片：{err}")
        }
    })?;

    let is_png = is_png_header(&header);
    if !is_png {
        let ext = source
            .extension()
            .and_then(|e| e.to_str())
            .map(|s| s.to_ascii_lowercase())
            .unwrap_or_default();
        if ext == "png" {
            return Err("所选文件不是有效的 PNG 图片。".to_owned());
        }
        if !CONVERTIBLE_EXTENSIONS.contains(&ext.as_str()) {
            return Err("封面仅支持 PNG、JPG、BMP 或 GIF 图片。".to_owned());
        }
    }

    let size = fs::metadata(&source)
        .map_err(|e| format!("无法读取所选封面图片大小：{e}"))?
        .len();
    let limit_mb = (max_bytes / (1024 * 1024)).max(1);
    if size > max_bytes {
        return Err(format!("封面图片不能大于 {limit_mb} MB。"));
    }

    if is_png {
        if let Some((w, h)) = read_png_dimensions(&header) {
            if w <= max_edge_px && h <= max_edge_px && size <= max_direct_png_bytes {
                return Ok(source);
            }
        }
    }

    let data = fs::read(&source).map_err(|e| format!("无法读取所选封面图片：{e}"))?;
    let mut hasher = Sha256::new();
    hasher.update(format!("max-edge={max_edge_px}:").as_bytes());
    hasher.update(&data);
    let hash = &hex::encode(hasher.finalize())[..16];

    fs::create_dir_all(covers_directory)
        .map_err(|e| format!("无法创建封面目录：{e}"))?;
    let destination = covers_directory.join(format!("cover-{hash}.png"));
    if destination.exists() {
        return Ok(destination);
    }

    if let Err(err) = convert_to_png(&source, &destination, max_edge_px) {
        let _ = fs::remove_file(&destination);
        return Err(err);
    }
    let out_header = read_header(&destination, PNG_SIGNATURE.len()).unwrap_or_default();
    if !is_png_header(&out_header) {
        let _ = fs::remove_file(&destination);
        return Err("无法把所选图片转换为 PNG。".to_owned());
    }
    Ok(destination)
}

#[cfg(test)]
mod tests {
    use super::*;
    use image::{ImageBuffer, Rgb};
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_dir(label: &str) -> PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!("sl-cover-{label}-{nanos}"));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn reuses_small_png_and_downscales_oversized_png_or_jpeg() {
        let dir = temp_dir("resize");
        let covers = dir.join("covers");

        let small_path = dir.join("small.png");
        let small_img = ImageBuffer::from_pixel(64, 32, Rgb([10u8, 20u8, 30u8]));
        small_img.save_with_format(&small_path, ImageFormat::Png).unwrap();
        let reused = ensure_png_cover(
            &small_path,
            &covers,
            MAX_SOURCE_BYTES,
            MAX_COVER_EDGE_PX,
            MAX_DIRECT_PNG_BYTES,
        )
        .unwrap();
        assert_eq!(reused, fs::canonicalize(&small_path).unwrap());

        let big_path = dir.join("big.png");
        let big_img = ImageBuffer::from_pixel(1600, 800, Rgb([200u8, 50u8, 10u8]));
        big_img.save_with_format(&big_path, ImageFormat::Png).unwrap();
        let converted = ensure_png_cover(
            &big_path,
            &covers,
            MAX_SOURCE_BYTES,
            MAX_COVER_EDGE_PX,
            MAX_DIRECT_PNG_BYTES,
        )
        .unwrap();
        assert_ne!(converted, fs::canonicalize(&big_path).unwrap());
        let header = read_header(&converted, 24).unwrap();
        let (w, h) = read_png_dimensions(&header).unwrap();
        assert!(w <= MAX_COVER_EDGE_PX && h <= MAX_COVER_EDGE_PX);
        assert_eq!((w, h), (1280, 640));

        let invalid = dir.join("bad.txt");
        fs::write(&invalid, b"not an image").unwrap();
        assert!(ensure_png_cover(
            &invalid,
            &covers,
            MAX_SOURCE_BYTES,
            MAX_COVER_EDGE_PX,
            MAX_DIRECT_PNG_BYTES
        )
        .is_err());

        let _ = fs::remove_dir_all(&dir);
    }
}
