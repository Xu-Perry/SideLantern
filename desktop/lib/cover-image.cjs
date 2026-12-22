'use strict';

const { createHash } = require('node:crypto');
const fs = require('node:fs/promises');
const path = require('node:path');

/** PNG signature bytes, as defined by the PNG specification. */
const PNG_SIGNATURE = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);

/** PNG IHDR chunk type identifier. */
const PNG_IHDR_TYPE = Buffer.from('IHDR', 'ascii');

/** Number of leading bytes required to inspect a PNG signature and IHDR dimensions. */
const PNG_HEADER_BYTES = 24;

/** Maximum width or height (in pixels) for cover images served to clients. */
const MAX_COVER_EDGE_PX = 1280;

/** Maximum size for returning a small PNG directly without re-encoding. */
const MAX_DIRECT_PNG_BYTES = 1.5 * 1024 * 1024;

/** Extensions the conversion helpers can turn into PNG. */
const CONVERTIBLE_EXTENSIONS = new Set(['.jpg', '.jpeg', '.bmp', '.gif']);

/** Upper bound for a source cover image before conversion. */
const MAX_SOURCE_BYTES = 32 * 1024 * 1024;

function isPngHeader(header) {
  return Buffer.isBuffer(header) && header.length >= PNG_SIGNATURE.length &&
    header.subarray(0, PNG_SIGNATURE.length).equals(PNG_SIGNATURE);
}

/**
 * Parse positive width and height from a PNG file's leading IHDR bytes.
 *
 * @param {Buffer} header Leading bytes of a candidate PNG file.
 * @returns {{width: number, height: number} | null} Dimensions when valid, otherwise null.
 */
function readPngDimensions(header) {
  if (!isPngHeader(header) || header.length < PNG_HEADER_BYTES) return null;
  if (header.readUInt32BE(8) !== 13 || !header.subarray(12, 16).equals(PNG_IHDR_TYPE)) return null;
  const width = header.readUInt32BE(16);
  const height = header.readUInt32BE(20);
  if (width === 0 || height === 0) return null;
  return {width, height};
}

async function readHeader(file, length = PNG_SIGNATURE.length) {
  const handle = await fs.open(file, 'r');
  try {
    const buffer = Buffer.alloc(length);
    const { bytesRead } = await handle.read(buffer, 0, length, 0);
    return buffer.subarray(0, bytesRead);
  } finally {
    await handle.close();
  }
}

function quote(value) {
  return `'${String(value).replaceAll("'", "''")}'`;
}

function defaultPowerShell() {
  return path.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe');
}

function parseSipsDimensions(output) {
  const text = typeof output === 'string' ? output : (output && typeof output.stdout === 'string' ? output.stdout : '');
  const widthMatch = /^\s*pixelWidth:\s*(\d+)\s*$/m.exec(text);
  const heightMatch = /^\s*pixelHeight:\s*(\d+)\s*$/m.exec(text);
  if (!widthMatch || !heightMatch) return null;
  const width = Number.parseInt(widthMatch[1], 10);
  const height = Number.parseInt(heightMatch[1], 10);
  if (!(width > 0 && height > 0)) return null;
  return {width, height};
}

/**
 * Create a converter that rewrites a Windows-supported image as PNG,
 * downscaling images larger than `maxEdgePx` while preserving aspect ratio.
 *
 * @param {object} options Conversion dependencies.
 * @param {Function} options.execFile Promisified `child_process.execFile`.
 * @param {string} [options.powershell] PowerShell executable to run.
 * @param {number} [options.maxEdgePx] Maximum output edge length in pixels.
 * @returns {Function} Converter accepting a source and destination path.
 */
function createWindowsPngConverter({execFile, powershell = defaultPowerShell(), maxEdgePx = MAX_COVER_EDGE_PX} = {}) {
  if (typeof execFile !== 'function') throw new TypeError('A process runner is required to convert cover images.');
  const limit = Math.max(1, Math.trunc(maxEdgePx));
  return async function convert(source, destination) {
    const resizeBranch = [
      `$scale = [Math]::Min([double]${limit} / $image.Width, [double]${limit} / $image.Height)`,
      `$tw = [Math]::Min(${limit}, [Math]::Max(1, [int][Math]::Round($image.Width * $scale)))`,
      `$th = [Math]::Min(${limit}, [Math]::Max(1, [int][Math]::Round($image.Height * $scale)))`,
      '$resized = New-Object System.Drawing.Bitmap($tw, $th)',
      '$graphics = [System.Drawing.Graphics]::FromImage($resized)',
      '$graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic',
      '$graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality',
      '$graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality',
      '$graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality',
      '$graphics.DrawImage($image, 0, 0, $tw, $th)',
      `$resized.Save(${quote(destination)}, [System.Drawing.Imaging.ImageFormat]::Png)`
    ].join('; ');
    const directBranch = `$image.Save(${quote(destination)}, [System.Drawing.Imaging.ImageFormat]::Png)`;
    const cleanup = [
      'if ($null -ne $graphics) { $graphics.Dispose() }',
      'if ($null -ne $resized) { $resized.Dispose() }',
      '$image.Dispose()'
    ].join('; ');
    const script = [
      'Add-Type -AssemblyName System.Drawing',
      `$image = [System.Drawing.Image]::FromFile(${quote(source)})`,
      '$resized = $null',
      '$graphics = $null',
      `try { if ($image.Width -gt ${limit} -or $image.Height -gt ${limit}) { ${resizeBranch} } else { ${directBranch} } } finally { ${cleanup} }`
    ].join('; ');
    await execFile(powershell, ['-NoProfile', '-NonInteractive', '-Command', script], {windowsHide: true, timeout: 30000});
  };
}

/**
 * Create a converter that rewrites a macOS-supported image as PNG using `sips`,
 * downscaling images larger than `maxEdgePx` without upscaling smaller ones.
 *
 * @param {object} options Conversion dependencies.
 * @param {Function} options.execFile Promisified `child_process.execFile`.
 * @param {string} [options.sips] `sips` executable path.
 * @param {number} [options.maxEdgePx] Maximum output edge length in pixels.
 * @returns {Function} Converter accepting a source and destination path.
 */
function createMacPngConverter({execFile, sips = '/usr/bin/sips', maxEdgePx = MAX_COVER_EDGE_PX} = {}) {
  if (typeof execFile !== 'function') throw new TypeError('A process runner is required to convert cover images.');
  const limit = Math.max(1, Math.trunc(maxEdgePx));
  return async function convert(source, destination) {
    const info = await execFile(sips, ['-g', 'pixelWidth', '-g', 'pixelHeight', source], {timeout: 30000});
    const dimensions = parseSipsDimensions(info);
    const args = dimensions && (dimensions.width > limit || dimensions.height > limit)
      ? ['-Z', String(limit), '-s', 'format', 'png', source, '--out', destination]
      : ['-s', 'format', 'png', source, '--out', destination];
    await execFile(sips, args, {timeout: 30000});
  };
}

async function exists(file) {
  try {
    await fs.access(file);
    return true;
  } catch {
    return false;
  }
}

/**
 * Resolve a user-chosen image into a cover PNG the host engine accepts.
 *
 * A valid PNG within the dimension and file-size thresholds is referenced where
 * it already lives. Oversized PNGs and other supported formats are converted
 * into the private covers directory as PNG without modifying the source file.
 *
 * @param {object} options Cover request.
 * @param {string} options.file Image chosen by the user.
 * @param {string} options.coversDirectory Directory receiving converted covers.
 * @param {Function} [options.convert] Converter used for non-PNG or oversized input.
 * @param {number} [options.maxBytes] Source size limit before conversion.
 * @param {number} [options.maxEdgePx] Maximum width or height for direct PNG reuse.
 * @param {number} [options.maxDirectPngBytes] Maximum byte size for direct PNG reuse.
 * @returns {Promise<string>} Absolute PNG path to store in `image-path`.
 */
async function ensurePngCover({
  file,
  coversDirectory,
  convert,
  maxBytes = MAX_SOURCE_BYTES,
  maxEdgePx = MAX_COVER_EDGE_PX,
  maxDirectPngBytes = MAX_DIRECT_PNG_BYTES
}) {
  const source = path.resolve(file);
  let header;
  try {
    header = await readHeader(source, PNG_HEADER_BYTES);
  } catch (error) {
    if (error.code === 'ENOENT') throw new Error('找不到所选封面图片。');
    throw error;
  }

  const isPng = isPngHeader(header);
  if (!isPng) {
    const extension = path.extname(source).toLowerCase();
    if (extension === '.png') throw new Error('所选文件不是有效的 PNG 图片。');
    if (!CONVERTIBLE_EXTENSIONS.has(extension)) throw new Error('封面仅支持 PNG、JPG、BMP 或 GIF 图片。');
  }

  const {size} = await fs.stat(source);
  const limitMb = Math.max(1, Math.round(maxBytes / 1024 / 1024));
  if (size > maxBytes) throw new Error(`封面图片不能大于 ${limitMb} MB。`);

  if (isPng) {
    const dimensions = readPngDimensions(header);
    if (dimensions && dimensions.width <= maxEdgePx && dimensions.height <= maxEdgePx && size <= maxDirectPngBytes) {
      return source;
    }
  }

  if (typeof convert !== 'function') throw new Error('当前环境无法把图片转换为 PNG。');

  const data = await fs.readFile(source);
  const hash = createHash('sha256').update(`max-edge=${maxEdgePx}:`).update(data).digest('hex').slice(0, 16);
  const name = `cover-${hash}.png`;
  await fs.mkdir(coversDirectory, {recursive: true});
  const destination = path.join(coversDirectory, name);
  if (await exists(destination)) return destination;

  try {
    await convert(source, destination);
  } catch (error) {
    await fs.rm(destination, {force: true});
    throw new Error('无法把所选图片转换为 PNG。', {cause: error});
  }
  if (!isPngHeader(await readHeader(destination).catch(() => Buffer.alloc(0)))) {
    await fs.rm(destination, {force: true});
    throw new Error('无法把所选图片转换为 PNG。');
  }
  return destination;
}

module.exports = {
  MAX_COVER_EDGE_PX,
  MAX_DIRECT_PNG_BYTES,
  MAX_SOURCE_BYTES,
  PNG_SIGNATURE,
  createMacPngConverter,
  createWindowsPngConverter,
  ensurePngCover,
  isPngHeader,
  readPngDimensions
};
