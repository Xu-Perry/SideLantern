'use strict';

const assert = require('node:assert/strict');
const {execFile} = require('node:child_process');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const test = require('node:test');
const {promisify} = require('node:util');
const zlib = require('node:zlib');
const {
  MAX_COVER_EDGE_PX,
  MAX_DIRECT_PNG_BYTES,
  PNG_SIGNATURE,
  createMacPngConverter,
  createWindowsPngConverter,
  ensurePngCover,
  isPngHeader,
  readPngDimensions
} = require('../lib/cover-image.cjs');

const execFileAsync = promisify(execFile);

function makePngHeader(width, height) {
  const ihdr = Buffer.alloc(16);
  ihdr.writeUInt32BE(13, 0);
  ihdr.write('IHDR', 4, 'ascii');
  ihdr.writeUInt32BE(width, 8);
  ihdr.writeUInt32BE(height, 12);
  return Buffer.concat([PNG_SIGNATURE, ihdr]);
}

function crc32(buffer) {
  let crc = 0xffffffff;
  for (let i = 0; i < buffer.length; i++) {
    crc ^= buffer[i];
    for (let j = 0; j < 8; j++) crc = (crc >>> 1) ^ (crc & 1 ? 0xedb88320 : 0);
  }
  return (crc ^ 0xffffffff) >>> 0;
}

function pngChunk(type, data) {
  const length = Buffer.alloc(4);
  length.writeUInt32BE(data.length, 0);
  const typeBuffer = Buffer.from(type, 'ascii');
  const crc = Buffer.alloc(4);
  crc.writeUInt32BE(crc32(Buffer.concat([typeBuffer, data])), 0);
  return Buffer.concat([length, typeBuffer, data, crc]);
}

function makeSolidPng(width, height) {
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0);
  ihdr.writeUInt32BE(height, 4);
  ihdr[8] = 8; // 8-bit depth
  ihdr[9] = 2; // RGB
  const raw = Buffer.alloc(height * (1 + width * 3));
  const idat = zlib.deflateSync(raw);
  return Buffer.concat([
    PNG_SIGNATURE,
    pngChunk('IHDR', ihdr),
    pngChunk('IDAT', idat),
    pngChunk('IEND', Buffer.alloc(0))
  ]);
}

const pngBytes = makePngHeader(640, 360);
const jpegBytes = Buffer.from([0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46]);

async function temporaryDirectory() {
  return fs.mkdtemp(path.join(os.tmpdir(), 'side-lantern-cover-'));
}

test('the PNG signature is recognised only from its exact leading bytes', () => {
  assert.equal(isPngHeader(pngBytes), true);
  assert.equal(isPngHeader(Buffer.from([0x89, 0x50, 0x4e, 0x47])), false);
  assert.equal(isPngHeader(Buffer.from('not a png at all')), false);
  assert.equal(isPngHeader('not a buffer'), false);
});

test('PNG IHDR dimensions are parsed from the leading 24 bytes', () => {
  assert.deepEqual(readPngDimensions(makePngHeader(3839, 2159)), {width: 3839, height: 2159});
  assert.deepEqual(readPngDimensions(makePngHeader(1280, 1280)), {width: 1280, height: 1280});
  assert.equal(readPngDimensions(makePngHeader(0, 100)), null);
  assert.equal(readPngDimensions(makePngHeader(100, 0)), null);
  assert.equal(readPngDimensions(pngBytes.subarray(0, 23)), null);
  const badChunk = Buffer.from(pngBytes);
  badChunk.write('IDAT', 12, 'ascii');
  assert.equal(readPngDimensions(badChunk), null);
  assert.equal(readPngDimensions(jpegBytes), null);
});

test('a valid small PNG is referenced where the user keeps it', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'Poster.PNG');
  await fs.writeFile(file, makePngHeader(MAX_COVER_EDGE_PX, MAX_COVER_EDGE_PX));

  const cover = await ensurePngCover({
    file,
    coversDirectory: path.join(directory, 'covers'),
    convert: async () => assert.fail('small PNG must not be converted')
  });

  assert.equal(cover, file);
  await assert.rejects(fs.access(path.join(directory, 'covers')), {code: 'ENOENT'});
});

test('an oversized-dimension PNG is converted into coversDirectory without modifying the source and reuses the cache', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'wallpaper-4k.png');
  const covers = path.join(directory, 'covers');
  const oversizedPng = makePngHeader(3839, 2159);
  await fs.writeFile(file, oversizedPng);
  const calls = [];
  const convert = async (source, destination) => {
    calls.push({source, destination});
    await fs.writeFile(destination, makePngHeader(1280, 720));
  };

  const first = await ensurePngCover({file, coversDirectory: covers, convert});
  const second = await ensurePngCover({file, coversDirectory: covers, convert});

  assert.equal(path.dirname(first), covers);
  assert.match(path.basename(first), /^cover-[0-9a-f]{16}\.png$/);
  assert.equal(first, second);
  assert.equal(calls.length, 1);
  assert.deepEqual(calls[0], {source: file, destination: first});
  assert.deepEqual(await fs.readFile(file), oversizedPng);
});

test('a PNG exceeding MAX_DIRECT_PNG_BYTES is routed through the converter without modifying the source', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'heavy.png');
  const covers = path.join(directory, 'covers');
  const heavyPng = Buffer.concat([makePngHeader(800, 600), Buffer.alloc(MAX_DIRECT_PNG_BYTES + 1)]);
  await fs.writeFile(file, heavyPng);
  let conversions = 0;

  const cover = await ensurePngCover({
    file,
    coversDirectory: covers,
    convert: async (source, destination) => {
      conversions++;
      assert.equal(source, file);
      await fs.writeFile(destination, makePngHeader(800, 600));
    }
  });

  assert.equal(path.dirname(cover), covers);
  assert.equal(conversions, 1);
  assert.equal((await fs.stat(file)).size, heavyPng.length);
});

test('a missing file reports a readable error', async () => {
  const directory = await temporaryDirectory();
  await assert.rejects(
    ensurePngCover({file: path.join(directory, 'absent.png'), coversDirectory: directory}),
    /找不到所选封面图片/
  );
});

test('a .png file that is not really a PNG is rejected', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'renamed.png');
  await fs.writeFile(file, jpegBytes);

  await assert.rejects(ensurePngCover({file, coversDirectory: path.join(directory, 'covers')}), /不是有效的 PNG/);
});

test('a JPEG is converted into the private covers directory', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'poster.jpg');
  const covers = path.join(directory, 'covers');
  await fs.writeFile(file, jpegBytes);
  const calls = [];

  const cover = await ensurePngCover({
    file,
    coversDirectory: covers,
    convert: async (source, destination) => {
      calls.push({source, destination});
      await fs.writeFile(destination, pngBytes);
    }
  });

  assert.equal(path.dirname(cover), covers);
  assert.match(path.basename(cover), /^cover-[0-9a-f]{16}\.png$/);
  assert.deepEqual(calls, [{source: file, destination: cover}]);
  assert.deepEqual(await fs.readFile(cover), pngBytes);
});

test('the same JPEG content reuses one converted cover', async () => {
  const directory = await temporaryDirectory();
  const covers = path.join(directory, 'covers');
  const first = path.join(directory, 'first.jpg');
  const second = path.join(directory, 'second.jpg');
  await fs.writeFile(first, jpegBytes);
  await fs.writeFile(second, jpegBytes);
  let conversions = 0;
  const convert = async (source, destination) => {
    conversions++;
    await fs.writeFile(destination, pngBytes);
  };

  const a = await ensurePngCover({file: first, coversDirectory: covers, convert});
  const b = await ensurePngCover({file: second, coversDirectory: covers, convert});

  assert.equal(a, b);
  assert.equal(conversions, 1);
});

test('an unsupported image type is rejected before any conversion', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'poster.webp');
  await fs.writeFile(file, Buffer.from('RIFF0000WEBP'));

  await assert.rejects(
    ensurePngCover({file, coversDirectory: directory, convert: async () => assert.fail('must not convert')}),
    /仅支持 PNG、JPG、BMP 或 GIF/
  );
});

test('a conversion that fails removes the partial cover and reports the failure', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'poster.jpg');
  const covers = path.join(directory, 'covers');
  await fs.writeFile(file, jpegBytes);

  await assert.rejects(ensurePngCover({
    file,
    coversDirectory: covers,
    convert: async (source, destination) => {
      await fs.writeFile(destination, Buffer.from('partial'));
      throw new Error('converter crashed');
    }
  }), /无法把所选图片转换为 PNG/);

  assert.deepEqual(await fs.readdir(covers), []);
});

test('a conversion that produces a non-PNG result is discarded', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'poster.jpg');
  const covers = path.join(directory, 'covers');
  await fs.writeFile(file, jpegBytes);

  await assert.rejects(ensurePngCover({
    file,
    coversDirectory: covers,
    convert: async (source, destination) => fs.writeFile(destination, jpegBytes)
  }), /无法把所选图片转换为 PNG/);

  assert.deepEqual(await fs.readdir(covers), []);
});

test('a source larger than the limit is rejected before conversion', async () => {
  const directory = await temporaryDirectory();
  const file = path.join(directory, 'huge.jpg');
  await fs.writeFile(file, jpegBytes);

  await assert.rejects(
    ensurePngCover({file, coversDirectory: directory, convert: async () => assert.fail('must not convert'), maxBytes: 4}),
    /不能大于 1 MB/
  );
});

test('the Windows conversion helper downscales oversized images without upscaling small ones and disposes resources', async () => {
  const calls = [];
  const convert = createWindowsPngConverter({
    powershell: 'powershell.exe',
    execFile: async (...args) => { calls.push(args); }
  });

  await convert("C:\\Users\\o'brien\\poster.jpg", 'C:\\covers\\poster.png');

  assert.equal(calls.length, 1);
  const [executable, args, options] = calls[0];
  assert.equal(executable, 'powershell.exe');
  assert.deepEqual(args.slice(0, 3), ['-NoProfile', '-NonInteractive', '-Command']);
  const script = args[3];
  assert.match(script, /System\.Drawing\.Imaging\.ImageFormat\]::Png/);
  assert.match(script, /C:\\Users\\o''brien\\poster\.jpg/);
  assert.match(script, /C:\\covers\\poster\.png/);
  assert.match(script, /\$image\.Width -gt 1280 -or \$image\.Height -gt 1280/);
  assert.match(script, /\[Math\]::Min\(\[double\]1280 \/ \$image\.Width, \[double\]1280 \/ \$image\.Height\)/);
  assert.match(script, /New-Object System\.Drawing\.Bitmap\(\$tw, \$th\)/);
  assert.match(script, /InterpolationMode\]::HighQualityBicubic/);
  assert.match(script, /\$resized\.Save\('C:\\covers\\poster\.png', \[System\.Drawing\.Imaging\.ImageFormat\]::Png\)/);
  assert.match(script, /\} else \{ \$image\.Save\('C:\\covers\\poster\.png', \[System\.Drawing\.Imaging\.ImageFormat\]::Png\) \}/);
  assert.match(script, /finally \{ if \(\$null -ne \$graphics\) \{ \$graphics\.Dispose\(\) \}; if \(\$null -ne \$resized\) \{ \$resized\.Dispose\(\) \}; \$image\.Dispose\(\) \}/);
  assert.deepEqual(options, {windowsHide: true, timeout: 30000});
});

test('the conversion helper requires a process runner', () => {
  assert.throws(() => createWindowsPngConverter({}), /process runner/);
  assert.throws(() => createMacPngConverter({}), /process runner/);
});

test('the macOS conversion helper skips -Z for small images and passes -Z 1280 for oversized images', async () => {
  const smallCalls = [];
  const convertSmall = createMacPngConverter({
    sips: '/usr/bin/sips',
    execFile: async (...args) => {
      smallCalls.push(args);
      if (args[1][0] === '-g') return {stdout: '/tmp/poster.jpg\n  pixelWidth: 200\n  pixelHeight: 100\n'};
      return {stdout: ''};
    }
  });

  await convertSmall('/tmp/poster.jpg', '/tmp/poster.png');

  assert.deepEqual(smallCalls, [
    ['/usr/bin/sips', ['-g', 'pixelWidth', '-g', 'pixelHeight', '/tmp/poster.jpg'], {timeout: 30000}],
    ['/usr/bin/sips', ['-s', 'format', 'png', '/tmp/poster.jpg', '--out', '/tmp/poster.png'], {timeout: 30000}]
  ]);

  const largeCalls = [];
  const convertLarge = createMacPngConverter({
    sips: '/usr/bin/sips',
    execFile: async (...args) => {
      largeCalls.push(args);
      if (args[1][0] === '-g') return {stdout: '/tmp/wallpaper.png\n  pixelWidth: 3839\n  pixelHeight: 2159\n'};
      return {stdout: ''};
    }
  });

  await convertLarge('/tmp/wallpaper.png', '/tmp/cover.png');

  assert.deepEqual(largeCalls, [
    ['/usr/bin/sips', ['-g', 'pixelWidth', '-g', 'pixelHeight', '/tmp/wallpaper.png'], {timeout: 30000}],
    ['/usr/bin/sips', ['-Z', '1280', '-s', 'format', 'png', '/tmp/wallpaper.png', '--out', '/tmp/cover.png'], {timeout: 30000}]
  ]);
});

test('macOS sips converter downscales a 3839x2159 PNG to <= 1280px and does not upscale a 200x100 JPEG', {
  skip: process.platform !== 'darwin'
}, async () => {
  const directory = await temporaryDirectory();
  const covers = path.join(directory, 'covers');
  const convert = createMacPngConverter({execFile: execFileAsync});

  const largePng = path.join(directory, 'wallpaper-4k.png');
  await fs.writeFile(largePng, makeSolidPng(3839, 2159));

  const resizedCover = await ensurePngCover({file: largePng, coversDirectory: covers, convert});
  assert.equal(path.dirname(resizedCover), covers);
  const resizedDims = readPngDimensions(await fs.readFile(resizedCover));
  assert.deepEqual(resizedDims, {width: 1280, height: 720});
  assert.deepEqual(readPngDimensions(await fs.readFile(largePng)), {width: 3839, height: 2159});

  const smallPng = path.join(directory, 'small-source.png');
  const smallJpg = path.join(directory, 'small-source.jpg');
  await fs.writeFile(smallPng, makeSolidPng(200, 100));
  await execFileAsync('/usr/bin/sips', ['-s', 'format', 'jpeg', smallPng, '--out', smallJpg]);

  const smallCover = await ensurePngCover({file: smallJpg, coversDirectory: covers, convert});
  assert.equal(path.dirname(smallCover), covers);
  const smallDims = readPngDimensions(await fs.readFile(smallCover));
  assert.deepEqual(smallDims, {width: 200, height: 100});
});
