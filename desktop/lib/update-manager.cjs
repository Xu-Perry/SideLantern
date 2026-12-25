'use strict';

const crypto = require('node:crypto');
const fsSync = require('node:fs');
const fs = require('node:fs/promises');
const path = require('node:path');
const { PassThrough, Readable } = require('node:stream');

const METADATA_URLS = Object.freeze([
  'https://sidelantern.com/releases.json',
  'https://dl.sidelantern.com/releases.json'
]);
const OFFICIAL_DOWNLOAD_PAGE = 'https://sidelantern.com/#download';

const MAX_METADATA_BYTES = 256 * 1024;
const METADATA_TIMEOUT_MS = 10_000;
const DOWNLOAD_STALL_TIMEOUT_MS = 30_000;
const MAX_REDIRECTS = 5;
const CHECK_THROTTLE_MS = 24 * 60 * 60 * 1000;
const COLD_START_DELAY_MS = 4_000;
const STALE_FILE_MAX_AGE_MS = 7 * 24 * 60 * 60 * 1000;
const PROGRESS_EMIT_INTERVAL_MS = 150;

const SEMVER_RE = /^(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?$/;
const NUMERIC_ID_RE = /^\d+$/;
const OS_VERSION_RE = /^\d+(?:\.\d+)*$/;
const SHA256_RE = /^[0-9a-f]{64}$/;
const FILENAME_VERSION_RE = /^SideLantern-(\d+\.\d+\.\d+(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?)-/i;

const REDIRECT_STATUSES = new Set([301, 302, 303, 307, 308]);
const METADATA_ALLOWED_HOSTS = new Set(['sidelantern.com', 'dl.sidelantern.com']);
const GITHUB_DOWNLOAD_HOST = 'github.com';
const GITHUB_DOWNLOAD_PREFIX = '/Xu-Perry/SideLantern/releases/download/';
const R2_DOWNLOAD_HOST = 'dl.sidelantern.com';
const GITHUB_ASSET_HOSTS = new Set([
  'objects.githubusercontent.com',
  'release-assets.githubusercontent.com'
]);

const PLATFORM_EXT = Object.freeze({
  'macos-arm64': '.dmg',
  'windows-x64': '.exe'
});

function createUpdaterError(code, message, cause) {
  const error = new Error(message, cause ? { cause } : undefined);
  error.code = code;
  return error;
}

/**
 * Resolve the metadata platform key for the current OS and CPU architecture.
 *
 * @param {string} [platform] Node `process.platform` value.
 * @param {string} [arch] Node `process.arch` value.
 * @returns {'macos-arm64' | 'windows-x64' | null} Platform key, or null when unsupported.
 */
function resolvePlatformKey(platform = process.platform, arch = process.arch) {
  if (platform === 'darwin' && arch === 'arm64') return 'macos-arm64';
  if (platform === 'win32' && arch === 'x64') return 'windows-x64';
  return null;
}

/**
 * Parse a SemVer 2.0.0 version string (strips optional leading `v`/`V` and `+build`).
 *
 * @param {string} raw Version string.
 * @returns {{ major: number, minor: number, patch: number, prerelease: string[], raw: string } | null}
 */
function parseSemver(raw) {
  if (typeof raw !== 'string') return null;
  let cleaned = raw.trim();
  if (!cleaned) return null;
  if (cleaned[0] === 'v' || cleaned[0] === 'V') cleaned = cleaned.slice(1);
  const plusIndex = cleaned.indexOf('+');
  if (plusIndex >= 0) cleaned = cleaned.slice(0, plusIndex);
  const match = SEMVER_RE.exec(cleaned);
  if (!match) return null;
  const major = Number(match[1]);
  const minor = Number(match[2]);
  const patch = Number(match[3]);
  if (!Number.isSafeInteger(major) || !Number.isSafeInteger(minor) || !Number.isSafeInteger(patch)) {
    return null;
  }
  const prerelease = match[4] ? match[4].split('.') : [];
  return { major, minor, patch, prerelease, raw: cleaned };
}

/**
 * Compare two SemVer 2.0.0 versions with numeric prerelease identifier ordering.
 *
 * @param {string} a First version string.
 * @param {string} b Second version string.
 * @returns {-1 | 0 | 1} Ordering result.
 */
function compareSemver(a, b) {
  const pa = parseSemver(a);
  const pb = parseSemver(b);
  if (!pa || !pb) {
    throw createUpdaterError('invalid_semver', `Invalid SemVer comparison: "${a}" vs "${b}"`);
  }
  if (pa.major !== pb.major) return pa.major < pb.major ? -1 : 1;
  if (pa.minor !== pb.minor) return pa.minor < pb.minor ? -1 : 1;
  if (pa.patch !== pb.patch) return pa.patch < pb.patch ? -1 : 1;

  const aPre = pa.prerelease;
  const bPre = pb.prerelease;
  if (aPre.length === 0 && bPre.length === 0) return 0;
  if (aPre.length === 0) return 1;
  if (bPre.length === 0) return -1;

  const len = Math.min(aPre.length, bPre.length);
  for (let i = 0; i < len; i += 1) {
    const idA = aPre[i];
    const idB = bPre[i];
    if (idA === idB) continue;
    const numA = NUMERIC_ID_RE.test(idA);
    const numB = NUMERIC_ID_RE.test(idB);
    if (numA && numB) {
      const bigA = BigInt(idA);
      const bigB = BigInt(idB);
      if (bigA !== bigB) return bigA < bigB ? -1 : 1;
      continue;
    }
    if (numA !== numB) return numA ? -1 : 1;
    return idA < idB ? -1 : 1;
  }
  if (aPre.length === bPre.length) return 0;
  return aPre.length < bPre.length ? -1 : 1;
}

/**
 * Derive update channel (`prerelease` or `stable`) from a version string.
 *
 * @param {string} version Version string.
 * @returns {'prerelease' | 'stable'} Channel identifier.
 */
function getChannelForVersion(version) {
  const parsed = parseSemver(version);
  return parsed && parsed.prerelease.length > 0 ? 'prerelease' : 'stable';
}

/**
 * Compare two dotted numeric OS version strings (e.g. `"15.2"` vs `"15.0"`, `"10.0.22621"` vs `"10.0.19041"`).
 *
 * @param {string} current Current OS version.
 * @param {string} minimum Minimum required OS version.
 * @returns {-1 | 0 | 1 | null} Ordering result, or null if either string cannot be parsed.
 */
function compareOsVersions(current, minimum) {
  if (typeof current !== 'string' || typeof minimum !== 'string') return null;
  const parseParts = (value) => {
    const trimmed = value.trim();
    if (!trimmed) return null;
    const parts = trimmed.split('.');
    if (parts.some((part) => !NUMERIC_ID_RE.test(part))) return null;
    return parts.map((part) => Number(part));
  };
  const a = parseParts(current);
  const b = parseParts(minimum);
  if (!a || !b) return null;
  const maxLen = Math.max(a.length, b.length);
  for (let i = 0; i < maxLen; i += 1) {
    const va = a[i] ?? 0;
    const vb = b[i] ?? 0;
    if (va !== vb) return va < vb ? -1 : 1;
  }
  return 0;
}

/**
 * Check whether an installer filename is a safe basename with no traversal characters.
 *
 * @param {unknown} filename Candidate filename.
 * @returns {boolean} True when safe.
 */
function isSafeFilename(filename) {
  if (typeof filename !== 'string') return false;
  if (!filename || filename !== filename.trim()) return false;
  if (filename === '.' || filename === '..') return false;
  if (filename.includes('/') || filename.includes('\\') || filename.includes('..')) return false;
  for (let i = 0; i < filename.length; i += 1) {
    const code = filename.charCodeAt(i);
    if (code < 0x20 || code === 0x7f) return false;
  }
  return true;
}

/**
 * Validate a URL against the strict HTTPS allowlist for metadata or installer downloads.
 *
 * @param {string} rawUrl URL to validate.
 * @param {{ purpose?: 'metadata' | 'download' }} [options] Validation purpose.
 * @returns {URL} Validated URL object.
 */
function validateAllowedUrl(rawUrl, { purpose = 'download' } = {}) {
  if (typeof rawUrl !== 'string' || !rawUrl.trim()) {
    throw createUpdaterError('url_blocked', 'Update URL is missing or empty.');
  }
  let parsed;
  try {
    parsed = new URL(rawUrl);
  } catch (error) {
    throw createUpdaterError('url_blocked', `Invalid update URL: ${rawUrl}`, error);
  }
  if (parsed.protocol !== 'https:') {
    throw createUpdaterError('url_blocked', `Blocked non-HTTPS update URL: ${parsed.protocol}`);
  }
  if (parsed.username || parsed.password) {
    throw createUpdaterError('url_blocked', 'Blocked update URL with embedded credentials.');
  }
  if (parsed.port) {
    throw createUpdaterError('url_blocked', `Blocked update URL with non-default port: ${parsed.port}`);
  }
  if (parsed.hash) {
    throw createUpdaterError('url_blocked', 'Blocked update URL with fragment.');
  }

  const rawWithoutScheme = rawUrl.replace(/^[a-zA-Z][a-zA-Z0-9+.-]*:\/\//, '');
  const rawPathEnd = rawWithoutScheme.search(/[?#]/);
  const rawAuthorityAndPath = rawPathEnd >= 0 ? rawWithoutScheme.slice(0, rawPathEnd) : rawWithoutScheme;
  const slashIdx = rawAuthorityAndPath.indexOf('/');
  const rawPath = slashIdx >= 0 ? rawAuthorityAndPath.slice(slashIdx) : '';

  if (/%2f|%5c|%00|%25/i.test(rawPath)) {
    throw createUpdaterError('url_blocked', 'Blocked update URL containing encoded path delimiter or double-encoding.');
  }

  const lastSlashIdx = rawPath.lastIndexOf('/');
  const rawBasename = lastSlashIdx >= 0 ? rawPath.slice(lastSlashIdx + 1) : rawPath;
  if (rawBasename.includes('%')) {
    throw createUpdaterError('url_blocked', 'Blocked update URL containing percent-encoding in filename segment.');
  }

  const hasTraversal = (value) =>
    value.includes('\\') ||
    value.includes('\0') ||
    value.split('/').some((seg) => seg === '..' || seg === '.');

  let currentDecoded = rawPath;
  for (let pass = 0; pass < 4; pass += 1) {
    if (hasTraversal(currentDecoded)) {
      throw createUpdaterError('url_blocked', 'Blocked update URL containing path traversal segments.');
    }
    let nextDecoded;
    try {
      nextDecoded = decodeURIComponent(currentDecoded);
    } catch (error) {
      throw createUpdaterError('url_blocked', 'Blocked update URL with malformed percent-encoding.', error);
    }
    if (nextDecoded === currentDecoded) break;
    currentDecoded = nextDecoded;
    if (hasTraversal(currentDecoded)) {
      throw createUpdaterError('url_blocked', 'Blocked update URL containing path traversal segments.');
    }
  }

  let decodedPath;
  try {
    decodedPath = decodeURIComponent(parsed.pathname);
  } catch (error) {
    throw createUpdaterError('url_blocked', 'Blocked update URL with malformed percent-encoding.', error);
  }
  if (hasTraversal(decodedPath)) {
    throw createUpdaterError('url_blocked', 'Blocked update URL containing path traversal segments.');
  }

  const host = parsed.hostname.toLowerCase();
  if (purpose === 'metadata') {
    if (parsed.search) {
      throw createUpdaterError('url_blocked', 'Blocked metadata URL with query parameters.');
    }
    if (rawPath.includes('%')) {
      throw createUpdaterError('url_blocked', 'Blocked metadata URL with percent-encoded path.');
    }
    if (!METADATA_ALLOWED_HOSTS.has(host) || parsed.pathname !== '/releases.json') {
      throw createUpdaterError('url_blocked', `Blocked disallowed metadata URL: ${host}${parsed.pathname}`);
    }
    return parsed;
  }

  const isR2 = host === R2_DOWNLOAD_HOST && parsed.pathname.startsWith('/v');
  const isGitHubRelease = host === GITHUB_DOWNLOAD_HOST && parsed.pathname.startsWith(GITHUB_DOWNLOAD_PREFIX);
  const isGitHubAsset = GITHUB_ASSET_HOSTS.has(host);
  if ((isR2 || isGitHubRelease) && rawPath.includes('%')) {
    throw createUpdaterError('url_blocked', 'Blocked download URL with percent-encoded path.');
  }
  if (!isR2 && !isGitHubRelease && !isGitHubAsset) {
    throw createUpdaterError('url_blocked', `Blocked disallowed download URL: ${host}${parsed.pathname}`);
  }
  return parsed;
}

function normalizeNotesList(value) {
  if (!Array.isArray(value)) return [];
  return value
    .filter((item) => typeof item === 'string')
    .map((item) => item.trim())
    .filter(Boolean);
}

/**
 * Validate parsed `releases.json` metadata and extract the candidate for `platformKey`.
 *
 * @param {unknown} data Parsed JSON payload.
 * @param {'macos-arm64' | 'windows-x64'} platformKey Target platform key.
 * @returns {object} Normalized candidate descriptor.
 */
function validatePlatformMetadata(data, platformKey) {
  if (!data || typeof data !== 'object' || Array.isArray(data)) {
    throw createUpdaterError('invalid_metadata', 'Release metadata must be a JSON object.');
  }
  if (data.schemaVersion !== 1) {
    throw createUpdaterError('invalid_metadata', `Unsupported metadata schemaVersion: ${data.schemaVersion}`);
  }
  if (!data.platforms || typeof data.platforms !== 'object' || Array.isArray(data.platforms)) {
    throw createUpdaterError('invalid_metadata', 'Release metadata is missing platforms map.');
  }
  const entry = data.platforms[platformKey];
  if (!entry || typeof entry !== 'object' || Array.isArray(entry)) {
    throw createUpdaterError('invalid_metadata', `Release metadata is missing platform "${platformKey}".`);
  }

  const parsedVersion = parseSemver(entry.version);
  if (!parsedVersion || entry.version !== parsedVersion.raw) {
    throw createUpdaterError('invalid_metadata', `Invalid version for "${platformKey}": ${entry.version}`);
  }
  if (entry.channel !== 'prerelease' && entry.channel !== 'stable') {
    throw createUpdaterError('invalid_metadata', `Invalid channel for "${platformKey}": ${entry.channel}`);
  }
  const expectedChannel = parsedVersion.prerelease.length > 0 ? 'prerelease' : 'stable';
  if (entry.channel !== expectedChannel) {
    throw createUpdaterError('invalid_metadata', `Channel "${entry.channel}" does not match version "${entry.version}".`);
  }
  if (entry.tag !== `v${entry.version}`) {
    throw createUpdaterError('invalid_metadata', `Tag "${entry.tag}" does not match version "v${entry.version}".`);
  }

  const expectedExt = PLATFORM_EXT[platformKey];
  if (!isSafeFilename(entry.filename) || (expectedExt && !entry.filename.toLowerCase().endsWith(expectedExt))) {
    throw createUpdaterError('invalid_metadata', `Unsafe or unexpected installer filename: ${entry.filename}`);
  }

  const validatedPrimary = validateAllowedUrl(entry.url, { purpose: 'download' });
  let validatedFallback = null;
  if (entry.fallbackUrl !== undefined && entry.fallbackUrl !== null && entry.fallbackUrl !== '') {
    validatedFallback = validateAllowedUrl(entry.fallbackUrl, { purpose: 'download' });
  }

  if (typeof entry.sha256 !== 'string' || !SHA256_RE.test(entry.sha256)) {
    throw createUpdaterError('invalid_metadata', `Invalid sha256 digest for "${platformKey}".`);
  }
  if (!Number.isSafeInteger(entry.sizeBytes) || entry.sizeBytes <= 0) {
    throw createUpdaterError('invalid_metadata', `Invalid sizeBytes for "${platformKey}".`);
  }
  const minOs = typeof entry.minOs === 'string' ? entry.minOs.trim() : '';
  if (!OS_VERSION_RE.test(minOs)) {
    throw createUpdaterError('invalid_metadata', `Invalid minOs for "${platformKey}": ${entry.minOs}`);
  }

  return {
    version: entry.version,
    channel: entry.channel,
    tag: entry.tag,
    publishedAt: typeof entry.publishedAt === 'string' ? entry.publishedAt : '',
    filename: entry.filename,
    url: validatedPrimary.toString(),
    fallbackUrl: validatedFallback ? validatedFallback.toString() : '',
    sha256: entry.sha256,
    sizeBytes: entry.sizeBytes,
    minOs,
    notes: {
      zh: normalizeNotesList(entry.notes?.zh),
      en: normalizeNotesList(entry.notes?.en)
    }
  };
}

/**
 * Determine whether a validated candidate should be offered to the user.
 *
 * @param {object} options Evaluation options.
 * @param {string} options.currentVersion Running app version.
 * @param {object} options.candidate Validated platform candidate.
 * @param {string} [options.osVersion] Current OS marketing version.
 * @param {string} [options.ignoredVersion] User-ignored version string.
 * @param {boolean} [options.manual] True when triggered explicitly by the user.
 * @returns {{ available: boolean, reason: string }}
 */
function shouldOfferUpdate({ currentVersion, candidate, osVersion = '', ignoredVersion = '', manual = false }) {
  const currentParsed = parseSemver(currentVersion);
  const candidateParsed = parseSemver(candidate?.version);
  if (!currentParsed || !candidateParsed) {
    return { available: false, reason: 'invalid_version' };
  }

  const currentChannel = currentParsed.prerelease.length > 0 ? 'prerelease' : 'stable';
  if (currentChannel === 'stable' && candidate.channel === 'prerelease') {
    return { available: false, reason: 'channel_mismatch' };
  }

  if (compareSemver(candidate.version, currentVersion) <= 0) {
    return { available: false, reason: 'up_to_date' };
  }

  if (osVersion && candidate.minOs) {
    const osCmp = compareOsVersions(osVersion, candidate.minOs);
    if (osCmp !== null && osCmp < 0) {
      return { available: false, reason: 'os_unsupported' };
    }
  }

  if (!manual && ignoredVersion && ignoredVersion === candidate.version) {
    return { available: false, reason: 'ignored' };
  }

  return { available: true, reason: 'update_available' };
}

function createAbortError(message = 'Operation canceled.') {
  const error = new Error(message);
  error.name = 'AbortError';
  error.code = 'canceled';
  return error;
}

function makeHeadersAdapter(rawHeaders = {}, overrides = {}) {
  const map = new Map();
  if (rawHeaders && typeof rawHeaders === 'object') {
    for (const [key, value] of Object.entries(rawHeaders)) {
      if (value === undefined || value === null) continue;
      const lower = key.toLowerCase();
      map.set(lower, Array.isArray(value) ? value.join(', ') : String(value));
    }
  }
  for (const [key, value] of Object.entries(overrides)) {
    if (value !== undefined && value !== null && value !== '') {
      map.set(key.toLowerCase(), String(value));
    }
  }
  return {
    get(name) {
      return map.get(String(name).toLowerCase()) ?? null;
    }
  };
}

async function discardBody(body) {
  if (!body) return;
  try {
    if (typeof body.cancel === 'function') {
      await body.cancel();
    } else if (typeof body.destroy === 'function') {
      body.destroy();
    }
  } catch {}
}

/**
 * Create a fetch-compatible transport backed by Electron's `net.request` with `redirect: 'manual'`.
 * Avoids `net.fetch`'s `opaqueredirect` limitation (electron/electron#43715) so every redirect hop
 * exposes its exact `Location` URL and status code while inheriting OS proxy settings.
 *
 * @param {object} options Adapter options.
 * @param {Function} options.netRequest Factory matching Electron's `net.request`.
 * @returns {Function} Fetch-compatible function returning `{ ok, status, type, headers, body, arrayBuffer }`.
 */
function createElectronNetFetch({ netRequest }) {
  if (typeof netRequest !== 'function') {
    throw new Error('createElectronNetFetch requires a netRequest function.');
  }
  return function electronNetFetch(url, { method = 'GET', redirect = 'manual', signal, headers } = {}) {
    return new Promise((resolve, reject) => {
      if (signal?.aborted) {
        reject(signal.reason instanceof Error ? signal.reason : createAbortError());
        return;
      }

      let req;
      let settled = false;
      let abortedByCaller = false;
      let responseBody = null;

      const onAbort = () => {
        abortedByCaller = true;
        const reason = signal?.reason instanceof Error ? signal.reason : createAbortError();
        try {
          req?.abort?.();
        } catch {}
        if (responseBody && !responseBody.destroyed) {
          responseBody.destroy(reason);
        }
        if (!settled) {
          settled = true;
          cleanup();
          reject(reason);
        }
      };

      const cleanup = () => {
        signal?.removeEventListener?.('abort', onAbort);
      };

      try {
        req = netRequest({ url, method, redirect });
      } catch (error) {
        cleanup();
        reject(error);
        return;
      }

      if (headers && typeof headers === 'object') {
        for (const [key, value] of Object.entries(headers)) {
          if (value !== undefined && value !== null) {
            req.setHeader?.(key, String(value));
          }
        }
      }

      signal?.addEventListener?.('abort', onAbort, { once: true });

      req.on('redirect', (statusCode, _redirectMethod, redirectUrl, responseHeaders) => {
        if (settled) return;
        settled = true;
        cleanup();
        const rawLoc = typeof redirectUrl === 'string' && redirectUrl.trim()
          ? redirectUrl.trim()
          : (Array.isArray(responseHeaders?.location) ? responseHeaders.location[0] : responseHeaders?.location);
        const adaptedHeaders = makeHeadersAdapter(responseHeaders, rawLoc ? { location: rawLoc } : {});
        try {
          req.abort?.();
        } catch {}
        resolve({
          ok: false,
          status: statusCode,
          type: 'basic',
          headers: adaptedHeaders,
          body: null,
          async arrayBuffer() {
            return new ArrayBuffer(0);
          }
        });
      });

      req.on('response', (res) => {
        if (settled) return;
        settled = true;
        let responseEnded = false;
        const body = new PassThrough();
        responseBody = body;
        let abortSent = false;
        const abortRequestIfNeeded = () => {
          cleanup();
          if (!responseEnded && !abortSent) {
            abortSent = true;
            abortedByCaller = true;
            try {
              req?.abort?.();
            } catch {}
          }
        };
        body.cancel = () => {
          abortRequestIfNeeded();
          if (!body.destroyed) body.destroy();
          return Promise.resolve();
        };
        body.once('close', abortRequestIfNeeded);

        const finishBodyCleanup = () => {
          cleanup();
        };

        res.on('data', (chunk) => {
          if (body.destroyed) return;
          const canContinue = body.write(chunk);
          if (!canContinue && typeof res.pause === 'function') {
            res.pause();
            body.once('drain', () => {
              if (!body.destroyed) res.resume?.();
            });
          }
        });
        res.on('end', () => {
          responseEnded = true;
          finishBodyCleanup();
          if (!body.destroyed && !body.writableEnded) body.end();
        });
        res.on('aborted', () => {
          finishBodyCleanup();
          if (!body.destroyed && !body.writableEnded) {
            body.destroy(abortedByCaller
              ? (signal?.reason instanceof Error ? signal.reason : createAbortError())
              : createUpdaterError('network', 'Download response was aborted.'));
          }
        });
        res.on('error', (error) => {
          finishBodyCleanup();
          if (!body.destroyed) body.destroy(error);
        });

        const status = Number(res.statusCode) || 0;
        resolve({
          ok: status >= 200 && status < 300,
          status,
          type: 'basic',
          headers: makeHeadersAdapter(res.headers),
          body,
          async arrayBuffer() {
            const chunks = [];
            for await (const chunk of body) {
              chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk));
            }
            const combined = Buffer.concat(chunks);
            return combined.buffer.slice(combined.byteOffset, combined.byteOffset + combined.byteLength);
          }
        });
      });

      req.on('abort', () => {
        if (!settled) {
          settled = true;
          cleanup();
          reject(abortedByCaller
            ? (signal?.reason instanceof Error ? signal.reason : createAbortError())
            : createAbortError('Request aborted.'));
        }
      });

      req.on('error', (error) => {
        if (abortedByCaller) return;
        if (!settled) {
          settled = true;
          cleanup();
          reject(error);
        } else if (responseBody && !responseBody.destroyed && !responseBody.writableEnded) {
          cleanup();
          responseBody.destroy(error);
        }
      });

      try {
        req.end();
      } catch (error) {
        if (!settled) {
          settled = true;
          cleanup();
          reject(error);
        }
      }
    });
  };
}

/**
 * Perform an HTTP GET while validating the initial URL and every redirect hop against the allowlist.
 *
 * @param {string} rawUrl Starting URL.
 * @param {object} options Fetch and validation options.
 * @param {Function} options.fetchFn Fetch implementation (e.g. Electron `net.fetch`).
 * @param {'metadata' | 'download'} [options.purpose] Allowlist policy to enforce.
 * @param {AbortSignal} [options.signal] Cancellation signal.
 * @param {number} [options.maxRedirects] Maximum redirect hops allowed.
 * @param {Record<string, string>} [options.headers] Optional request headers.
 * @returns {Promise<{ response: Response, finalUrl: string }>}
 */
async function fetchWithValidatedRedirects(
  rawUrl,
  {
    fetchFn,
    purpose = 'download',
    signal,
    maxRedirects = MAX_REDIRECTS,
    headers
  }
) {
  let currentUrl = validateAllowedUrl(rawUrl, { purpose });
  for (let hop = 0; hop <= maxRedirects; hop += 1) {
    if (signal?.aborted) {
      throw signal.reason instanceof Error ? signal.reason : createAbortError();
    }
    const response = await fetchFn(currentUrl.toString(), {
      method: 'GET',
      redirect: 'manual',
      signal,
      ...(headers ? { headers } : {})
    });

    if (response.type === 'opaqueredirect') {
      throw createUpdaterError('url_blocked', 'Blocked opaque redirect response.');
    }

    if (REDIRECT_STATUSES.has(response.status)) {
      await discardBody(response.body);
      const location = response.headers?.get?.('location');
      if (!location || !location.trim()) {
        throw createUpdaterError('url_blocked', `Redirect HTTP ${response.status} missing Location header.`);
      }
      if (hop >= maxRedirects) {
        throw createUpdaterError('too_many_redirects', `Exceeded maximum redirect count (${maxRedirects}).`);
      }
      let nextUrl;
      try {
        nextUrl = new URL(location, currentUrl);
      } catch (error) {
        throw createUpdaterError('url_blocked', `Invalid redirect Location header: ${location}`, error);
      }
      currentUrl = validateAllowedUrl(nextUrl.toString(), { purpose });
      continue;
    }

    return { response, finalUrl: currentUrl.toString() };
  }
  throw createUpdaterError('too_many_redirects', `Exceeded maximum redirect count (${maxRedirects}).`);
}

/**
 * Read a fetch response body as UTF-8 text while enforcing a strict maximum byte length.
 *
 * @param {Response} response Fetch response.
 * @param {number} maxBytes Maximum permitted body size in bytes.
 * @returns {Promise<string>} Decoded UTF-8 body.
 */
async function readBoundedText(response, maxBytes = MAX_METADATA_BYTES) {
  const lengthHeader = response.headers?.get?.('content-length');
  if (lengthHeader !== null && lengthHeader !== undefined && lengthHeader !== '') {
    const declared = Number(lengthHeader);
    if (Number.isFinite(declared) && declared > maxBytes) {
      await discardBody(response.body);
      throw createUpdaterError('metadata_too_large', `Metadata response exceeds ${maxBytes} bytes (${declared}).`);
    }
  }

  if (!response.body) {
    const buffer = Buffer.from(await response.arrayBuffer());
    if (buffer.byteLength > maxBytes) {
      throw createUpdaterError('metadata_too_large', `Metadata response exceeds ${maxBytes} bytes (${buffer.byteLength}).`);
    }
    return buffer.toString('utf8');
  }

  const chunks = [];
  let total = 0;
  if (typeof response.body.getReader === 'function') {
    const reader = response.body.getReader();
    try {
      while (true) {
        const { done, value } = await reader.read();
        if (done) break;
        const buf = Buffer.from(value);
        total += buf.byteLength;
        if (total > maxBytes) {
          await reader.cancel().catch(() => {});
          throw createUpdaterError('metadata_too_large', `Metadata response exceeds ${maxBytes} bytes.`);
        }
        chunks.push(buf);
      }
    } finally {
      reader.releaseLock?.();
    }
  } else {
    for await (const chunk of response.body) {
      const buf = Buffer.from(chunk);
      total += buf.byteLength;
      if (total > maxBytes) {
        await discardBody(response.body);
        throw createUpdaterError('metadata_too_large', `Metadata response exceeds ${maxBytes} bytes.`);
      }
      chunks.push(buf);
    }
  }
  return Buffer.concat(chunks, total).toString('utf8');
}

function toNodeAsyncIterable(body) {
  if (!body) {
    throw createUpdaterError('network', 'Download response has an empty body.');
  }
  if (typeof body[Symbol.asyncIterator] === 'function') {
    return body;
  }
  if (typeof body.getReader === 'function' && typeof Readable.fromWeb === 'function') {
    return Readable.fromWeb(body);
  }
  throw createUpdaterError('network', 'Download response body is not readable.');
}

async function closeWriteStream(stream) {
  if (!stream) return;
  if (stream.closed) return;
  await new Promise((resolve) => {
    const done = () => resolve();
    stream.once('close', done);
    stream.once('error', done);
    if (!stream.destroyed) {
      try {
        stream.destroy();
      } catch {
        resolve();
      }
    }
  });
}

async function unlinkQuietly(fsImpl, filePath) {
  try {
    await fsImpl.unlink(filePath);
  } catch (error) {
    if (error?.code !== 'ENOENT') {
      // Ignore secondary cleanup errors.
    }
  }
}

/**
 * Remove stale `.part` files, outdated installer binaries (`<= currentVersion`), and files older than `maxAgeMs`.
 *
 * @param {object} options Cleanup parameters.
 * @param {string} options.updatesDir Updates cache directory.
 * @param {string} options.currentVersion Running app version.
 * @param {number} [options.now] Current epoch timestamp in ms.
 * @param {number} [options.maxAgeMs] Maximum file age in ms.
 * @param {object} [options.fsImpl] Filesystem promises implementation.
 * @param {Function} [options.log] Logger callback.
 * @returns {Promise<string[]>} Removed filenames.
 */
async function cleanupUpdatesDirectory({
  updatesDir,
  currentVersion,
  now = Date.now(),
  maxAgeMs = STALE_FILE_MAX_AGE_MS,
  fsImpl = fs,
  log = () => {}
}) {
  const removed = [];
  let entries;
  try {
    entries = await fsImpl.readdir(updatesDir);
  } catch (error) {
    if (error?.code === 'ENOENT') return removed;
    log(`updater cleanup skipped: ${error?.message || error}`);
    return removed;
  }

  const hasCurrentSemver = Boolean(parseSemver(currentVersion));
  for (const name of entries) {
    if (!isSafeFilename(name)) continue;
    const fullPath = path.join(updatesDir, name);
    let stat;
    try {
      stat = await fsImpl.stat(fullPath);
    } catch {
      continue;
    }
    if (!stat.isFile()) continue;

    let shouldDelete = false;
    if (name.endsWith('.part')) {
      shouldDelete = true;
    } else if (now - stat.mtimeMs > maxAgeMs) {
      shouldDelete = true;
    } else if (hasCurrentSemver && (name.toLowerCase().endsWith('.dmg') || name.toLowerCase().endsWith('.exe'))) {
      const match = FILENAME_VERSION_RE.exec(name);
      if (match && parseSemver(match[1])) {
        try {
          if (compareSemver(match[1], currentVersion) <= 0) {
            shouldDelete = true;
          }
        } catch {}
      }
    }

    if (shouldDelete) {
      try {
        await fsImpl.unlink(fullPath);
        removed.push(name);
      } catch (error) {
        log(`updater failed to prune ${name}: ${error?.message || error}`);
      }
    }
  }
  return removed;
}

function classifyError(error, fallbackCode = 'network') {
  if (error?.name === 'AbortError' || error?.code === 'canceled') {
    return { code: 'canceled', message: error?.message || 'Canceled.' };
  }
  if (error?.name === 'TimeoutError' || error?.code === 'timeout') {
    return { code: 'timeout', message: error?.message || 'Request timed out.' };
  }
  const code = typeof error?.code === 'string' && error.code ? error.code : fallbackCode;
  return { code, message: error?.message || String(error) };
}

function normalizePersistedState(raw) {
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) {
    return { lastCheckedAt: 0, ignoredVersion: '' };
  }
  const lastCheckedAt = Number.isFinite(raw.lastCheckedAt) && raw.lastCheckedAt > 0
    ? Math.floor(raw.lastCheckedAt)
    : 0;
  const ignoredVersion = typeof raw.ignoredVersion === 'string' && parseSemver(raw.ignoredVersion)
    ? parseSemver(raw.ignoredVersion).raw
    : '';
  return { lastCheckedAt, ignoredVersion };
}

/**
 * Create a main-process update manager managing metadata checks, verified downloads, and installer handoff.
 *
 * @param {object} options Manager dependencies and configuration.
 * @returns {object} Update manager instance.
 */
function createUpdateManager({
  dataDir,
  updatesDir = path.join(dataDir, 'updates'),
  stateFile = path.join(dataDir, 'update-state.json'),
  currentVersion,
  platform = process.platform,
  arch = process.arch,
  packaged = false,
  getOsVersion = () => '',
  fetchFn = globalThis.fetch,
  openPath = async () => 'openPath unavailable',
  openExternal = async () => {},
  isPlayerActive = () => false,
  getHostSessionCount = async () => 0,
  requestQuit = async () => {},
  onChange = () => {},
  onLog = () => {},
  now = () => Date.now(),
  metadataUrls = METADATA_URLS,
  downloadPageUrl = OFFICIAL_DOWNLOAD_PAGE,
  metadataTimeoutMs = METADATA_TIMEOUT_MS,
  stallTimeoutMs = DOWNLOAD_STALL_TIMEOUT_MS,
  throttleMs = CHECK_THROTTLE_MS,
  coldStartDelayMs = COLD_START_DELAY_MS,
  maxMetadataBytes = MAX_METADATA_BYTES,
  maxRedirects = MAX_REDIRECTS,
  fsImpl = fs,
  createWriteStream = fsSync.createWriteStream,
  setTimeoutFn = setTimeout,
  clearTimeoutFn = clearTimeout
}) {
  const platformKey = resolvePlatformKey(platform, arch);
  const supported = Boolean(platformKey);
  const channel = getChannelForVersion(currentVersion);

  let persisted = { lastCheckedAt: 0, ignoredVersion: '' };
  let persistedWrite = Promise.resolve();
  let autoCheckTimer = null;
  let activeDownloadAbort = null;
  let downloadPromise = null;
  let checkPromise = null;
  let disposed = false;

  const state = {
    supported,
    packaged: Boolean(packaged),
    platformKey,
    currentVersion,
    channel,
    phase: supported ? 'idle' : 'unsupported',
    available: null,
    progress: { bytesReceived: 0, totalBytes: 0, percent: 0 },
    downloadedPath: '',
    dmgOpened: false,
    error: null,
    lastCheckedAt: 0,
    ignoredVersion: '',
    bannerDismissed: false,
    dismissedVersion: '',
    silentDiscovery: false,
    manualCheck: false,
    streamActive: false,
    osUnsupportedMinOs: ''
  };

  function snapshot() {
    return {
      ...state,
      available: state.available
        ? {
            ...state.available,
            notes: {
              zh: [...(state.available.notes?.zh || [])],
              en: [...(state.available.notes?.en || [])]
            }
          }
        : null,
      progress: { ...state.progress },
      error: state.error ? { ...state.error } : null
    };
  }

  function emit() {
    if (disposed) return;
    try {
      onChange(snapshot());
    } catch (error) {
      onLog(`updater onChange failed: ${error?.message || error}`);
    }
  }

  async function savePersisted() {
    const payload = JSON.stringify(persisted, null, 2);
    const tmpPath = `${stateFile}.tmp`;
    const job = persistedWrite.then(async () => {
      await fsImpl.mkdir(path.dirname(stateFile), { recursive: true });
      await fsImpl.writeFile(tmpPath, payload, 'utf8');
      await fsImpl.rename(tmpPath, stateFile);
    });
    persistedWrite = job.catch((error) => {
      onLog(`updater failed to persist state: ${error?.message || error}`);
    });
    await job.catch(() => {});
  }

  async function loadPersisted() {
    try {
      const raw = JSON.parse(await fsImpl.readFile(stateFile, 'utf8'));
      persisted = normalizePersistedState(raw);
    } catch (error) {
      if (error?.code !== 'ENOENT') {
        onLog(`updater ignored unreadable state file: ${error?.message || error}`);
      }
      persisted = { lastCheckedAt: 0, ignoredVersion: '' };
    }
    state.lastCheckedAt = persisted.lastCheckedAt;
    state.ignoredVersion = persisted.ignoredVersion;
  }

  async function isAnyStreamActive() {
    const playerActive = Boolean(isPlayerActive());
    let hostSessionCount = 0;
    try {
      hostSessionCount = Number(await getHostSessionCount()) || 0;
    } catch {
      hostSessionCount = 0;
    }
    return {
      active: playerActive || hostSessionCount > 0,
      playerActive,
      hostSessionCount
    };
  }

  async function init() {
    await loadPersisted();
    const removed = await cleanupUpdatesDirectory({
      updatesDir,
      currentVersion,
      now: now(),
      fsImpl,
      log: onLog
    });
    if (removed.length > 0) {
      onLog(`updater pruned ${removed.length} stale file(s): ${removed.join(', ')}`);
    }
    emit();
    return snapshot();
  }

  function clearAutoCheckTimer() {
    if (autoCheckTimer !== null) {
      clearTimeoutFn(autoCheckTimer);
      autoCheckTimer = null;
    }
  }

  function scheduleAutoCheck() {
    clearAutoCheckTimer();
    if (disposed || !supported || !packaged) return;
    autoCheckTimer = setTimeoutFn(() => {
      autoCheckTimer = null;
      void checkForUpdates({ manual: false }).catch(() => {});
    }, coldStartDelayMs);
    autoCheckTimer?.unref?.();
  }

  async function fetchMetadataCandidate() {
    let lastError = null;
    for (const url of metadataUrls) {
      const controller = new AbortController();
      let timeoutHandle = null;
      let timedOut = false;
      try {
        timeoutHandle = setTimeoutFn(() => {
          timedOut = true;
          controller.abort(createUpdaterError('timeout', `Metadata request timed out after ${metadataTimeoutMs}ms.`));
        }, metadataTimeoutMs);
        timeoutHandle?.unref?.();

        const { response } = await fetchWithValidatedRedirects(url, {
          fetchFn,
          purpose: 'metadata',
          signal: controller.signal,
          maxRedirects,
          headers: { Accept: 'application/json' }
        });
        if (!response.ok) {
          await discardBody(response.body);
          throw createUpdaterError('http_error', `Metadata request failed with HTTP ${response.status}.`);
        }
        const text = await readBoundedText(response, maxMetadataBytes);
        let parsed;
        try {
          parsed = JSON.parse(text);
        } catch (error) {
          throw createUpdaterError('invalid_metadata', 'Release metadata is not valid JSON.', error);
        }
        return validatePlatformMetadata(parsed, platformKey);
      } catch (error) {
        if (timedOut) {
          lastError = createUpdaterError('timeout', `Metadata request timed out after ${metadataTimeoutMs}ms.`, error);
        } else {
          lastError = error;
        }
        onLog(`updater metadata fetch failed (${url}): ${lastError?.message || lastError}`);
      } finally {
        if (timeoutHandle !== null) clearTimeoutFn(timeoutHandle);
      }
    }
    throw lastError || createUpdaterError('network', 'Could not fetch release metadata.');
  }

  async function checkForUpdates({ manual = true } = {}) {
    if (!supported) {
      state.phase = 'unsupported';
      emit();
      return snapshot();
    }
    if (checkPromise) {
      return checkPromise;
    }
    if (state.phase === 'downloading' || state.phase === 'verifying' || state.phase === 'installing') {
      return snapshot();
    }

    if (!manual) {
      if (!packaged) return snapshot();
      if (state.phase === 'ready') return snapshot();
      const currentTime = now();
      if (persisted.lastCheckedAt > 0 && currentTime - persisted.lastCheckedAt < throttleMs) {
        return snapshot();
      }
      const streaming = await isAnyStreamActive();
      if (streaming.active) {
        onLog('updater skipped silent check while streaming is active');
        return snapshot();
      }
    }

    const previousPhase = state.phase;
    const previousAvailable = state.available;
    state.manualCheck = Boolean(manual);
    state.phase = 'checking';
    state.error = null;
    state.streamActive = false;
    state.osUnsupportedMinOs = '';
    emit();

    const job = (async () => {
      try {
        const candidate = await fetchMetadataCandidate();
        persisted = { ...persisted, lastCheckedAt: now() };
        state.lastCheckedAt = persisted.lastCheckedAt;
        await savePersisted();

        let osVersion = '';
        try {
          osVersion = String(getOsVersion() || '');
        } catch {
          osVersion = '';
        }

        const evaluation = shouldOfferUpdate({
          currentVersion,
          candidate,
          osVersion,
          ignoredVersion: persisted.ignoredVersion,
          manual
        });

        if (evaluation.available) {
          if (state.ignoredVersion && state.ignoredVersion !== candidate.version && compareSemver(candidate.version, state.ignoredVersion) > 0) {
            persisted = { ...persisted, ignoredVersion: '' };
            state.ignoredVersion = '';
            await savePersisted();
          }

          let streamActiveNow = false;
          if (!manual) {
            const streaming = await isAnyStreamActive();
            streamActiveNow = streaming.active;
          }

          state.available = candidate;
          state.progress = { bytesReceived: 0, totalBytes: candidate.sizeBytes, percent: 0 };
          state.downloadedPath = '';
          state.dmgOpened = false;
          state.error = null;
          state.phase = 'available';
          state.streamActive = streamActiveNow;
          state.silentDiscovery = !manual;
          if (state.dismissedVersion !== candidate.version) {
            state.bannerDismissed = false;
            state.dismissedVersion = '';
          }
          onLog(`updater found v${candidate.version} (manual=${manual}, streamActive=${streamActiveNow})`);
        } else if (evaluation.reason === 'os_unsupported') {
          state.available = candidate;
          state.osUnsupportedMinOs = candidate.minOs;
          state.error = {
            code: 'os_unsupported',
            message: `Version ${candidate.version} requires OS ${candidate.minOs} or newer.`
          };
          state.phase = manual ? 'error' : 'idle';
          state.silentDiscovery = false;
          onLog(`updater skipped v${candidate.version}: requires OS >= ${candidate.minOs} (current=${osVersion})`);
        } else {
          if (previousPhase !== 'ready') {
            state.available = null;
            state.downloadedPath = '';
            state.dmgOpened = false;
            state.progress = { bytesReceived: 0, totalBytes: 0, percent: 0 };
          }
          state.silentDiscovery = false;
          state.phase = manual || evaluation.reason === 'up_to_date' ? 'up_to_date' : 'idle';
        }
      } catch (error) {
        const classified = classifyError(error);
        onLog(`updater check failed (${classified.code}): ${classified.message}`);
        if (manual) {
          state.phase = 'error';
          state.error = classified;
          state.available = previousAvailable;
        } else {
          state.phase = previousPhase === 'ready' ? 'ready' : 'idle';
          state.error = null;
        }
      } finally {
        checkPromise = null;
        emit();
      }
      return snapshot();
    })();

    checkPromise = job;
    return job;
  }

  async function downloadFromSingleUrl(url, candidate, partPath, userSignal) {
    const attemptController = new AbortController();
    const signal = attemptController.signal;
    let stallTimer = null;
    let stalled = false;
    let fileStream = null;
    let completed = false;
    const hash = crypto.createHash('sha256');
    let bytesReceived = 0;
    let lastEmitAt = 0;
    let lastPercent = -1;

    const onUserAbort = () => {
      const reason = userSignal?.reason instanceof Error ? userSignal.reason : createAbortError();
      attemptController.abort(reason);
    };
    if (userSignal?.aborted) {
      onUserAbort();
    } else {
      userSignal?.addEventListener?.('abort', onUserAbort, { once: true });
    }

    const resetStallTimer = () => {
      if (stallTimer !== null) clearTimeoutFn(stallTimer);
      stallTimer = setTimeoutFn(() => {
        if (userSignal?.aborted) return;
        stalled = true;
        attemptController.abort(createUpdaterError('timeout', `Download stalled for ${stallTimeoutMs}ms.`));
      }, stallTimeoutMs);
      stallTimer?.unref?.();
    };

    try {
      resetStallTimer();
      const { response } = await fetchWithValidatedRedirects(url, {
        fetchFn,
        purpose: 'download',
        signal,
        maxRedirects
      });
      if (!response.ok) {
        await discardBody(response.body);
        throw createUpdaterError('http_error', `Download failed with HTTP ${response.status}.`);
      }

      const contentLength = response.headers?.get?.('content-length');
      if (contentLength !== null && contentLength !== undefined && contentLength !== '') {
        const declared = Number(contentLength);
        if (Number.isFinite(declared) && declared > 0 && declared !== candidate.sizeBytes) {
          await discardBody(response.body);
          throw createUpdaterError(
            'size_mismatch',
            `Expected ${candidate.sizeBytes} bytes, server declared ${declared} bytes.`
          );
        }
      }

      await fsImpl.mkdir(updatesDir, { recursive: true });
      fileStream = createWriteStream(partPath, { flags: 'w' });
      const streamErrorPromise = new Promise((_, reject) => {
        fileStream.once('error', reject);
      });
      streamErrorPromise.catch(() => {});

      const source = toNodeAsyncIterable(response.body);
      let rejectAbort;
      const abortPromise = new Promise((_, reject) => {
        rejectAbort = reject;
      });
      abortPromise.catch(() => {});
      const onAbort = () => {
        const reason = signal.reason instanceof Error ? signal.reason : createAbortError();
        try {
          source.destroy?.(reason);
        } catch {}
        try {
          response.body?.cancel?.().catch(() => {});
        } catch {}
        rejectAbort(reason);
      };
      if (signal.aborted) {
        onAbort();
      } else {
        signal.addEventListener('abort', onAbort, { once: true });
      }
      try {
        const iterator = source[Symbol.asyncIterator]();
        while (true) {
          const { done, value: chunk } = await Promise.race([iterator.next(), abortPromise]);
          if (done) break;
          if (signal.aborted) {
            throw signal.reason instanceof Error ? signal.reason : createAbortError();
          }
          resetStallTimer();
          const buf = Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk);
          bytesReceived += buf.byteLength;
          if (bytesReceived > candidate.sizeBytes) {
            await discardBody(response.body);
            throw createUpdaterError(
              'size_mismatch',
              `Downloaded data exceeded expected size of ${candidate.sizeBytes} bytes.`
            );
          }
          hash.update(buf);
          const canWrite = fileStream.write(buf);
          if (!canWrite) {
            await Promise.race([
              new Promise((resolve) => fileStream.once('drain', resolve)),
              streamErrorPromise,
              abortPromise
            ]);
          }

          const percent = Math.min(100, Math.floor((bytesReceived / candidate.sizeBytes) * 100));
          const currentTime = now();
          if (percent !== lastPercent && (currentTime - lastEmitAt >= PROGRESS_EMIT_INTERVAL_MS || bytesReceived === candidate.sizeBytes)) {
            lastPercent = percent;
            lastEmitAt = currentTime;
            state.progress = { bytesReceived, totalBytes: candidate.sizeBytes, percent };
            emit();
          }
        }
      } finally {
        signal.removeEventListener('abort', onAbort);
      }

      if (stallTimer !== null) {
        clearTimeoutFn(stallTimer);
        stallTimer = null;
      }

      const endingStream = fileStream;
      await Promise.race([
        new Promise((resolve, reject) => {
          let settled = false;
          const finish = (err) => {
            if (settled) return;
            settled = true;
            if (err) reject(err);
            else resolve();
          };
          endingStream.once('close', () => finish());
          endingStream.end((err) => {
            if (err) finish(err);
            else if (endingStream.closed) finish();
          });
        }),
        streamErrorPromise
      ]);
      fileStream = null;

      if (bytesReceived !== candidate.sizeBytes) {
        throw createUpdaterError(
          'size_mismatch',
          `Incomplete download: received ${bytesReceived} of ${candidate.sizeBytes} bytes.`
        );
      }

      state.progress = { bytesReceived, totalBytes: candidate.sizeBytes, percent: 100 };
      state.phase = 'verifying';
      emit();

      const actualDigest = hash.digest('hex');
      const expectedBuf = Buffer.from(candidate.sha256, 'hex');
      const actualBuf = Buffer.from(actualDigest, 'hex');
      if (actualBuf.length !== expectedBuf.length || !crypto.timingSafeEqual(actualBuf, expectedBuf)) {
        throw createUpdaterError(
          'sha256_mismatch',
          `SHA-256 verification failed: expected ${candidate.sha256}, got ${actualDigest}.`
        );
      }

      completed = true;
      return { bytesReceived, sha256: actualDigest };
    } catch (error) {
      if (userSignal?.aborted) {
        throw userSignal.reason instanceof Error ? userSignal.reason : createAbortError();
      }
      if (stalled) {
        throw createUpdaterError('timeout', `Download stalled for ${stallTimeoutMs}ms.`, error);
      }
      throw error;
    } finally {
      userSignal?.removeEventListener?.('abort', onUserAbort);
      if (stallTimer !== null) clearTimeoutFn(stallTimer);
      if (fileStream) {
        await closeWriteStream(fileStream);
        fileStream = null;
      }
      if (!completed) {
        await unlinkQuietly(fsImpl, partPath);
      }
    }
  }

  function downloadUpdate() {
    if (!supported || !state.available) {
      return snapshot();
    }
    if (
      downloadPromise ||
      state.phase === 'checking' ||
      state.phase === 'downloading' ||
      state.phase === 'verifying' ||
      state.phase === 'ready' ||
      state.phase === 'installing'
    ) {
      return snapshot();
    }
    if (state.osUnsupportedMinOs || state.error?.code === 'os_unsupported') {
      return snapshot();
    }
    let osVersion = '';
    try {
      osVersion = String(getOsVersion() || '');
    } catch {
      osVersion = '';
    }
    if (osVersion && state.available.minOs) {
      const osCmp = compareOsVersions(osVersion, state.available.minOs);
      if (osCmp !== null && osCmp < 0) {
        state.osUnsupportedMinOs = state.available.minOs;
        state.error = {
          code: 'os_unsupported',
          message: `Version ${state.available.version} requires OS ${state.available.minOs} or newer.`
        };
        state.phase = 'error';
        emit();
        return snapshot();
      }
    }

    const candidate = state.available;
    const partPath = path.join(updatesDir, `${candidate.filename}.part`);
    const finalPath = path.join(updatesDir, candidate.filename);
    const controller = new AbortController();
    activeDownloadAbort = controller;

    state.phase = 'downloading';
    state.error = null;
    state.downloadedPath = '';
    state.dmgOpened = false;
    state.progress = { bytesReceived: 0, totalBytes: candidate.sizeBytes, percent: 0 };
    emit();

    const urlsToTry = [candidate.url];
    if (candidate.fallbackUrl && candidate.fallbackUrl !== candidate.url) {
      urlsToTry.push(candidate.fallbackUrl);
    }

    downloadPromise = (async () => {
      try {
        let lastError = null;
        let succeeded = false;
        for (let i = 0; i < urlsToTry.length; i += 1) {
          const url = urlsToTry[i];
          try {
            await downloadFromSingleUrl(url, candidate, partPath, controller.signal);
            succeeded = true;
            break;
          } catch (error) {
            lastError = error;
            const classified = classifyError(error);
            if (
              classified.code === 'canceled' ||
              classified.code === 'sha256_mismatch' ||
              classified.code === 'size_mismatch' ||
              classified.code === 'url_blocked'
            ) {
              throw error;
            }
            if (i + 1 < urlsToTry.length) {
              onLog(`updater primary download failed (${classified.code}), retrying fallback URL`);
              state.phase = 'downloading';
              state.progress = { bytesReceived: 0, totalBytes: candidate.sizeBytes, percent: 0 };
              emit();
            }
          }
        }
        if (!succeeded) {
          throw lastError || createUpdaterError('network', 'Download failed.');
        }

        await fsImpl.rename(partPath, finalPath);
        state.downloadedPath = finalPath;
        state.phase = 'ready';
        state.error = null;
        state.dmgOpened = false;
        onLog(`updater downloaded and verified ${candidate.filename}`);
      } catch (error) {
        await unlinkQuietly(fsImpl, partPath);
        const classified = classifyError(error);
        if (classified.code === 'canceled') {
          state.phase = 'available';
          state.error = null;
          state.progress = { bytesReceived: 0, totalBytes: candidate.sizeBytes, percent: 0 };
          onLog('updater download canceled');
        } else {
          state.phase = 'error';
          state.error = classified;
          state.downloadedPath = '';
          onLog(`updater download failed (${classified.code}): ${classified.message}`);
        }
      } finally {
        activeDownloadAbort = null;
        downloadPromise = null;
        emit();
      }
    })();

    return snapshot();
  }

  async function cancelDownload() {
    const active = activeDownloadAbort;
    const pending = downloadPromise;
    if (active) {
      active.abort(createAbortError('Download canceled by user.'));
    }
    if (pending) {
      await pending;
    }
    if (state.available && state.phase === 'downloading') {
      state.phase = 'available';
      state.error = null;
      state.progress = { bytesReceived: 0, totalBytes: state.available.sizeBytes, percent: 0 };
      emit();
    }
    return snapshot();
  }

  async function ignoreVersion(version) {
    const target = typeof version === 'string' && version.trim()
      ? version.trim()
      : state.available?.version || '';
    const parsed = parseSemver(target);
    if (!parsed) return snapshot();

    persisted = { ...persisted, ignoredVersion: parsed.raw };
    state.ignoredVersion = parsed.raw;
    state.bannerDismissed = true;
    state.dismissedVersion = parsed.raw;
    state.silentDiscovery = false;
    await savePersisted();

    if (state.phase === 'available' || (state.phase === 'error' && state.available?.version === parsed.raw)) {
      state.phase = 'idle';
      state.available = null;
      state.error = null;
      state.progress = { bytesReceived: 0, totalBytes: 0, percent: 0 };
    }
    emit();
    return snapshot();
  }

  function dismissBanner() {
    state.bannerDismissed = true;
    if (state.available?.version) {
      state.dismissedVersion = state.available.version;
    }
    emit();
    return snapshot();
  }

  async function installUpdate() {
    if (!supported || state.phase !== 'ready' || !state.downloadedPath) {
      return { ok: false, reason: 'not_ready', state: snapshot() };
    }
    if (!packaged) {
      state.error = { code: 'dev_mode', message: 'Installer launch is disabled in unpackaged dev builds.' };
      emit();
      return { ok: false, reason: 'dev_mode', state: snapshot() };
    }

    const streaming = await isAnyStreamActive();
    if (streaming.active) {
      state.streamActive = true;
      emit();
      onLog(`updater blocked install while streaming active (host=${streaming.hostSessionCount}, player=${streaming.playerActive})`);
      return {
        ok: false,
        reason: 'stream_active',
        hostSessionCount: streaming.hostSessionCount,
        playerActive: streaming.playerActive,
        state: snapshot()
      };
    }
    state.streamActive = false;

    try {
      await fsImpl.access(state.downloadedPath);
    } catch (error) {
      state.phase = 'error';
      state.downloadedPath = '';
      state.error = { code: 'install_failed', message: 'Verified installer file is missing. Please download again.' };
      emit();
      return { ok: false, reason: 'missing_file', error: error?.message || '', state: snapshot() };
    }

    const openError = await openPath(state.downloadedPath);
    if (openError) {
      state.phase = 'error';
      state.error = { code: 'install_failed', message: String(openError) };
      emit();
      onLog(`updater failed to open installer: ${openError}`);
      return { ok: false, reason: 'install_failed', error: String(openError), state: snapshot() };
    }

    if (platform === 'win32') {
      state.phase = 'installing';
      state.error = null;
      emit();
      onLog(`updater launched Windows installer ${path.basename(state.downloadedPath)}; requesting graceful quit`);
      try {
        const quitResult = await requestQuit({ source: 'updater', force: false });
        if (quitResult === false || quitResult?.canceled) {
          state.phase = 'ready';
          state.error = null;
          if (quitResult?.sessionCount > 0) {
            state.streamActive = true;
          }
          emit();
          onLog('updater quit was canceled; restored phase to ready');
          return { ok: false, reason: quitResult?.sessionCount > 0 ? 'stream_active' : 'quit_canceled', state: snapshot() };
        }
      } catch (error) {
        state.phase = 'ready';
        state.error = { code: 'install_failed', message: error?.message || String(error) };
        emit();
        onLog(`updater requestQuit failed: ${error?.message || error}`);
        return { ok: false, reason: 'quit_failed', error: error?.message || String(error), state: snapshot() };
      }
      return { ok: true, action: 'launched_installer', state: snapshot() };
    }

    // macOS: mount verified .dmg in Finder and let the user drag it to Applications.
    state.dmgOpened = true;
    state.error = null;
    emit();
    onLog(`updater mounted macOS dmg ${path.basename(state.downloadedPath)}`);
    return { ok: true, action: 'mounted_dmg', state: snapshot() };
  }

  async function quitForInstall() {
    const streaming = await isAnyStreamActive();
    if (streaming.active) {
      state.streamActive = true;
      emit();
      return {
        ok: false,
        reason: 'stream_active',
        hostSessionCount: streaming.hostSessionCount,
        playerActive: streaming.playerActive,
        state: snapshot()
      };
    }
    state.streamActive = false;
    emit();
    onLog('updater quitting app for macOS drag-install');
    await requestQuit({ source: 'updater', force: false });
    return { ok: true, action: 'quitting', state: snapshot() };
  }

  async function openDownloadPage() {
    await openExternal(downloadPageUrl);
    return true;
  }

  function dispose() {
    disposed = true;
    clearAutoCheckTimer();
    if (activeDownloadAbort) {
      activeDownloadAbort.abort(createAbortError('Application shutting down.'));
      activeDownloadAbort = null;
    }
  }

  return {
    init,
    getState: snapshot,
    scheduleAutoCheck,
    checkForUpdates,
    downloadUpdate,
    cancelDownload,
    ignoreVersion,
    dismissBanner,
    installUpdate,
    quitForInstall,
    openDownloadPage,
    waitForDownload: () => downloadPromise || Promise.resolve(),
    dispose
  };
}

module.exports = {
  CHECK_THROTTLE_MS,
  COLD_START_DELAY_MS,
  DOWNLOAD_STALL_TIMEOUT_MS,
  MAX_METADATA_BYTES,
  MAX_REDIRECTS,
  METADATA_TIMEOUT_MS,
  METADATA_URLS,
  OFFICIAL_DOWNLOAD_PAGE,
  STALE_FILE_MAX_AGE_MS,
  cleanupUpdatesDirectory,
  compareOsVersions,
  compareSemver,
  createElectronNetFetch,
  createUpdateManager,
  discardBody,
  fetchWithValidatedRedirects,
  getChannelForVersion,
  isSafeFilename,
  parseSemver,
  readBoundedText,
  resolvePlatformKey,
  shouldOfferUpdate,
  validateAllowedUrl,
  validatePlatformMetadata
};
