import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const REPO_URL = 'https://github.com/Xu-Perry/SideLantern';
const DOWNLOAD_HOST = 'dl.sidelantern.com';
const GITHUB_HOST = 'github.com';
const GITHUB_DOWNLOAD_PREFIX = '/Xu-Perry/SideLantern/releases/download/';
const TESTFLIGHT_HOST = 'testflight.apple.com';

const PLATFORM_ORDER = [
  ['macos-arm64', 'macos'],
  ['windows-x64', 'windows'],
  ['linux-x64', 'linux'],
  ['ios-testflight', 'ios'],
  ['android-apk', 'android']
];
const ALLOWED_PLATFORM_IDS = new Set(PLATFORM_ORDER.map(([platformId]) => platformId));
const OPTIONAL_PLATFORM_IDS = new Set(['linux-x64']);
const ALLOWED_LINUX_EXTENSIONS = ['.AppImage.zip', '.zip', '.AppImage'];

const CHANNELS = new Set(['prerelease', 'stable']);
const SHA256_RE = /^[0-9a-f]{64}$/;
const TAG_RE = /^v\d+\.\d+\.\d+(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$/;
const SEMVER_RE = /^\d+\.\d+\.\d+(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$/;
const DATE_RE = /^\d{4}-\d{2}-\d{2}$/;
const ISO_UTC_RE = /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?Z$/;
const TESTFLIGHT_JOIN_PATH_RE = /^\/join\/[A-Za-z0-9]+$/;

function isNonEmptyString(value) {
  return typeof value === 'string' && value.trim().length > 0;
}

function isPositiveInteger(value) {
  return Number.isSafeInteger(value) && value > 0;
}

function isValidIsoTimestamp(value) {
  return typeof value === 'string' && ISO_UTC_RE.test(value) && Number.isFinite(Date.parse(value));
}

function isValidCalendarDate(value) {
  if (typeof value !== 'string' || !DATE_RE.test(value)) {
    return false;
  }
  const parsed = new Date(`${value}T00:00:00Z`);
  return Number.isFinite(parsed.getTime()) && parsed.toISOString().slice(0, 10) === value;
}

function isSafeFilename(filename) {
  if (!isNonEmptyString(filename)) {
    return false;
  }
  return (
    filename !== '.' &&
    filename !== '..' &&
    !filename.includes('/') &&
    !filename.includes('\\') &&
    !filename.includes('..') &&
    filename === filename.trim()
  );
}

function parseSafeHttpsUrl(rawUrl, errors, fieldPath) {
  if (!isNonEmptyString(rawUrl)) {
    errors.push(`${fieldPath} must be a non-empty HTTPS URL string`);
    return null;
  }
  let parsed;
  try {
    parsed = new URL(rawUrl);
  } catch {
    errors.push(`${fieldPath} is not a valid URL: ${rawUrl}`);
    return null;
  }
  if (parsed.protocol !== 'https:') {
    errors.push(`${fieldPath} must use https:// scheme`);
    return null;
  }
  if (parsed.username || parsed.password) {
    errors.push(`${fieldPath} must not contain embedded credentials`);
    return null;
  }
  if (parsed.port) {
    errors.push(`${fieldPath} must not specify a non-default port`);
    return null;
  }
  if (parsed.search || parsed.hash) {
    errors.push(`${fieldPath} must not contain query parameters or fragments`);
    return null;
  }
  let decodedPath;
  try {
    decodedPath = decodeURIComponent(parsed.pathname);
  } catch {
    errors.push(`${fieldPath} contains malformed URL encoding`);
    return null;
  }
  if (decodedPath.split('/').some((seg) => seg === '..' || seg === '.') || decodedPath.includes('\\')) {
    errors.push(`${fieldPath} must not contain path traversal segments`);
    return null;
  }
  return parsed;
}

function validatePrimaryDownloadUrl(rawUrl, expectedTag, expectedFilename, errors, fieldPath) {
  const parsed = parseSafeHttpsUrl(rawUrl, errors, fieldPath);
  if (!parsed) {
    return;
  }
  if (parsed.hostname !== DOWNLOAD_HOST || !parsed.pathname.startsWith('/v')) {
    errors.push(`${fieldPath} must be hosted on https://${DOWNLOAD_HOST}/v...`);
    return;
  }
  if (expectedTag && expectedFilename) {
    const expectedPath = `/${expectedTag}/${expectedFilename}`;
    if (parsed.pathname !== expectedPath) {
      errors.push(`${fieldPath} path must match ${expectedPath}`);
    }
  }
}

function validateFallbackDownloadUrl(rawUrl, expectedTag, expectedFilename, errors, fieldPath) {
  const parsed = parseSafeHttpsUrl(rawUrl, errors, fieldPath);
  if (!parsed) {
    return;
  }
  if (parsed.hostname !== GITHUB_HOST || !parsed.pathname.startsWith(GITHUB_DOWNLOAD_PREFIX)) {
    errors.push(`${fieldPath} must be hosted on https://${GITHUB_HOST}${GITHUB_DOWNLOAD_PREFIX}...`);
    return;
  }
  if (expectedTag && expectedFilename) {
    const expectedPath = `${GITHUB_DOWNLOAD_PREFIX}${expectedTag}/${expectedFilename}`;
    if (parsed.pathname !== expectedPath) {
      errors.push(`${fieldPath} path must match ${expectedPath}`);
    }
  }
}

function validateNotes(notes, errors, fieldPath) {
  if (!notes || typeof notes !== 'object' || Array.isArray(notes)) {
    errors.push(`${fieldPath} must be an object with zh and en string arrays`);
    return;
  }
  for (const lang of ['zh', 'en']) {
    const items = notes[lang];
    if (!Array.isArray(items) || items.length === 0 || !items.every(isNonEmptyString)) {
      errors.push(`${fieldPath}.${lang} must be a non-empty array of non-empty strings`);
    }
  }
}

function validateWebsiteFields(website, expectedKey, isIos, errors, fieldPath) {
  if (!website || typeof website !== 'object' || Array.isArray(website)) {
    errors.push(`${fieldPath} must be an object`);
    return;
  }
  if (website.key !== expectedKey) {
    errors.push(`${fieldPath}.key must be "${expectedKey}"`);
  }
  const requiredStrings = [
    'name',
    'badgeZh',
    'badgeEn',
    'requirementZh',
    'requirementEn',
    'size',
    'noteZh',
    'noteEn'
  ];
  if (isIos) {
    requiredStrings.push('filename', 'secondaryLabelZh', 'secondaryLabelEn');
  }
  for (const key of requiredStrings) {
    if (!isNonEmptyString(website[key])) {
      errors.push(`${fieldPath}.${key} must be a non-empty string`);
    }
  }
}

function validateCommonPlatform(entry, platformId, expectedWebsiteKey, errors) {
  const prefix = `platforms.${platformId}`;
  if (!entry || typeof entry !== 'object' || Array.isArray(entry)) {
    errors.push(`${prefix} must be an object`);
    return false;
  }
  if (typeof entry.version !== 'string' || !SEMVER_RE.test(entry.version)) {
    errors.push(`${prefix}.version must be valid SemVer without leading "v"`);
  }
  if (!CHANNELS.has(entry.channel)) {
    errors.push(`${prefix}.channel must be "prerelease" or "stable"`);
  }
  if (typeof entry.tag !== 'string' || !TAG_RE.test(entry.tag)) {
    errors.push(`${prefix}.tag must be a valid Git release tag (e.g. "v0.0.5-rc.8")`);
  }
  if (!isValidIsoTimestamp(entry.publishedAt)) {
    errors.push(`${prefix}.publishedAt must be an ISO-8601 UTC timestamp`);
  }
  validateNotes(entry.notes, errors, `${prefix}.notes`);
  validateWebsiteFields(entry.website, expectedWebsiteKey, platformId === 'ios-testflight', errors, `${prefix}.website`);
  return true;
}

/**
 * Validate the parsed `website/releases.json` metadata object.
 *
 * @param {unknown} data Parsed JSON metadata.
 * @returns {string[]} Array of validation error messages (empty when valid).
 */
export function validateReleasesMetadata(data) {
  const errors = [];
  if (!data || typeof data !== 'object' || Array.isArray(data)) {
    return ['Root metadata must be a JSON object'];
  }

  if (data.schemaVersion !== 1) {
    errors.push('schemaVersion must be 1');
  }
  if (!isValidIsoTimestamp(data.updatedAt)) {
    errors.push('updatedAt must be an ISO-8601 UTC timestamp');
  }
  if (typeof data.latestTag !== 'string' || !TAG_RE.test(data.latestTag)) {
    errors.push('latestTag must be a valid Git release tag (e.g. "v0.0.5-rc.8")');
  }
  if (!isValidCalendarDate(data.releaseDate)) {
    errors.push('releaseDate must be a valid YYYY-MM-DD date');
  }
  if (data.repoUrl !== REPO_URL) {
    errors.push(`repoUrl must be "${REPO_URL}"`);
  }
  if (typeof data.latestTag === 'string' && TAG_RE.test(data.latestTag)) {
    validatePrimaryDownloadUrl(data.checksumsUrl, data.latestTag, 'SHA256SUMS.txt', errors, 'checksumsUrl');
  } else {
    validatePrimaryDownloadUrl(data.checksumsUrl, null, null, errors, 'checksumsUrl');
  }

  if (!data.platforms || typeof data.platforms !== 'object' || Array.isArray(data.platforms)) {
    errors.push('platforms must be an object');
    return errors;
  }

  for (const key of Object.keys(data.platforms)) {
    if (!ALLOWED_PLATFORM_IDS.has(key)) {
      errors.push(`platforms.${key} is not a supported platform key`);
    }
  }

  for (const [platformId, websiteKey] of PLATFORM_ORDER) {
    const entry = data.platforms[platformId];
    if (entry === undefined && OPTIONAL_PLATFORM_IDS.has(platformId)) {
      continue;
    }
    if (!validateCommonPlatform(entry, platformId, websiteKey, errors)) {
      continue;
    }
    const prefix = `platforms.${platformId}`;
    const validTag = typeof entry.tag === 'string' && TAG_RE.test(entry.tag) ? entry.tag : null;

    if (platformId === 'ios-testflight') {
      const validDisplayVersion = typeof entry.displayVersion === 'string' && SEMVER_RE.test(entry.displayVersion);
      if (!validDisplayVersion) {
        errors.push(`${prefix}.displayVersion must be valid SemVer without leading "v"`);
      } else {
        if (validTag && entry.tag !== `v${entry.displayVersion}`) {
          errors.push(`${prefix}.tag must equal "v${entry.displayVersion}"`);
        }
        const expectedChannel = entry.displayVersion.includes('-') ? 'prerelease' : 'stable';
        if (CHANNELS.has(entry.channel) && entry.channel !== expectedChannel) {
          errors.push(`${prefix}.channel must be "${expectedChannel}" for displayVersion "${entry.displayVersion}"`);
        }
      }
      if (!isPositiveInteger(entry.buildNumber)) {
        errors.push(`${prefix}.buildNumber must be a positive integer`);
      }
      if (!isNonEmptyString(entry.minOs)) {
        errors.push(`${prefix}.minOs must be a non-empty string`);
      }
      const tfUrl = parseSafeHttpsUrl(entry.testflightUrl, errors, `${prefix}.testflightUrl`);
      if (tfUrl && (tfUrl.hostname !== TESTFLIGHT_HOST || !TESTFLIGHT_JOIN_PATH_RE.test(tfUrl.pathname))) {
        errors.push(`${prefix}.testflightUrl must be hosted on https://${TESTFLIGHT_HOST}/join/<alnum>`);
      }
      const parsedIpa = parseSafeHttpsUrl(entry.unsignedIpaUrl, errors, `${prefix}.unsignedIpaUrl`);
      let ipaFilename = null;
      if (parsedIpa) {
        if (parsedIpa.hostname !== DOWNLOAD_HOST || !parsedIpa.pathname.startsWith('/v')) {
          errors.push(`${prefix}.unsignedIpaUrl must be hosted on https://${DOWNLOAD_HOST}/v...`);
        } else if (parsedIpa.pathname.endsWith('/')) {
          errors.push(`${prefix}.unsignedIpaUrl must not have a trailing slash`);
        } else {
          const parts = parsedIpa.pathname.slice(1).split('/');
          if (parts.length !== 2) {
            errors.push(`${prefix}.unsignedIpaUrl path must have exact format /<tag>/<filename>.ipa`);
          } else {
            const [urlTag, urlFilename] = parts;
            if (validTag && urlTag !== validTag) {
              errors.push(`${prefix}.unsignedIpaUrl tag "${urlTag}" must match ${prefix}.tag "${validTag}"`);
            }
            if (!isSafeFilename(urlFilename) || !urlFilename.endsWith('.ipa')) {
              errors.push(`${prefix}.unsignedIpaUrl filename must be a safe .ipa basename`);
            } else {
              ipaFilename = urlFilename;
            }
          }
        }
      }
      if (ipaFilename && validTag) {
        validateFallbackDownloadUrl(entry.unsignedIpaFallbackUrl, validTag, ipaFilename, errors, `${prefix}.unsignedIpaFallbackUrl`);
      } else {
        const parsedFallback = parseSafeHttpsUrl(entry.unsignedIpaFallbackUrl, errors, `${prefix}.unsignedIpaFallbackUrl`);
        if (parsedFallback) {
          if (parsedFallback.hostname !== GITHUB_HOST || !parsedFallback.pathname.startsWith(GITHUB_DOWNLOAD_PREFIX)) {
            errors.push(`${prefix}.unsignedIpaFallbackUrl must be hosted on https://${GITHUB_HOST}${GITHUB_DOWNLOAD_PREFIX}...`);
          } else {
            const rest = parsedFallback.pathname.slice(GITHUB_DOWNLOAD_PREFIX.length);
            const parts = rest.split('/');
            if (parsedFallback.pathname.endsWith('/') || parts.length !== 2 || !isSafeFilename(parts[1]) || !parts[1].endsWith('.ipa')) {
              errors.push(`${prefix}.unsignedIpaFallbackUrl path must have exact format ${GITHUB_DOWNLOAD_PREFIX}<tag>/<filename>.ipa`);
            } else if (validTag && parts[0] !== validTag) {
              errors.push(`${prefix}.unsignedIpaFallbackUrl tag "${parts[0]}" must match ${prefix}.tag "${validTag}"`);
            }
          }
        }
      }
      if (typeof entry.unsignedIpaSha256 !== 'string' || !SHA256_RE.test(entry.unsignedIpaSha256)) {
        errors.push(`${prefix}.unsignedIpaSha256 must be 64 lowercase hex characters`);
      }
      if (!isPositiveInteger(entry.unsignedIpaSizeBytes)) {
        errors.push(`${prefix}.unsignedIpaSizeBytes must be a positive integer`);
      }
      continue;
    }

    if (typeof entry.version === 'string' && SEMVER_RE.test(entry.version)) {
      if (validTag && entry.tag !== `v${entry.version}`) {
        errors.push(`${prefix}.tag must equal "v${entry.version}"`);
      }
      const expectedChannel = entry.version.includes('-') ? 'prerelease' : 'stable';
      if (CHANNELS.has(entry.channel) && entry.channel !== expectedChannel) {
        errors.push(`${prefix}.channel must be "${expectedChannel}" for version "${entry.version}"`);
      }
    }

    const validFilename = isSafeFilename(entry.filename) ? entry.filename : null;
    if (!validFilename) {
      errors.push(`${prefix}.filename must be a safe basename without path separators`);
    }
    validatePrimaryDownloadUrl(entry.url, validTag, validFilename, errors, `${prefix}.url`);
    validateFallbackDownloadUrl(entry.fallbackUrl, validTag, validFilename, errors, `${prefix}.fallbackUrl`);
    if (typeof entry.sha256 !== 'string' || !SHA256_RE.test(entry.sha256)) {
      errors.push(`${prefix}.sha256 must be 64 lowercase hex characters`);
    }
    if (!isPositiveInteger(entry.sizeBytes)) {
      errors.push(`${prefix}.sizeBytes must be a positive integer`);
    }

    if (platformId === 'android-apk') {
      if (!isPositiveInteger(entry.minSdk)) {
        errors.push(`${prefix}.minSdk must be a positive integer`);
      }
      if (!isPositiveInteger(entry.versionCode)) {
        errors.push(`${prefix}.versionCode must be a positive integer`);
      }
    } else if (platformId === 'linux-x64') {
      if (validFilename && !ALLOWED_LINUX_EXTENSIONS.some((ext) => validFilename.endsWith(ext))) {
        errors.push(`${prefix}.filename must end with .AppImage.zip, .zip, or .AppImage`);
      }
      if (entry.minOs !== undefined && !isNonEmptyString(entry.minOs)) {
        errors.push(`${prefix}.minOs must be a non-empty string when provided`);
      }
    } else if (!isNonEmptyString(entry.minOs)) {
      errors.push(`${prefix}.minOs must be a non-empty string`);
    }
  }

  return errors;
}

function formatEntry(key, value, indent) {
  return `${indent}${key}: ${JSON.stringify(value)}`;
}

/**
 * Render deterministic `website/releases.js` content from validated metadata.
 *
 * @param {object} data Validated `website/releases.json` metadata object.
 * @returns {string} JavaScript file content for `website/releases.js`.
 */
export function renderReleasesJs(data) {
  const renderPlatformBlock = (entries) => entries.map(([k, v]) => formatEntry(k, v, '      ')).join(',\n');

  const platformSections = [];
  for (const [platformId, websiteKey] of PLATFORM_ORDER) {
    const entry = data.platforms[platformId];
    if (!entry) {
      continue;
    }
    const entries =
      platformId === 'ios-testflight'
        ? [
            ['id', entry.website.key],
            ['name', entry.website.name],
            ['badgeZh', entry.website.badgeZh],
            ['badgeEn', entry.website.badgeEn],
            ['requirementZh', entry.website.requirementZh],
            ['requirementEn', entry.website.requirementEn],
            ['filename', entry.website.filename],
            ['size', entry.website.size],
            ['url', entry.testflightUrl],
            ['secondaryUrl', entry.unsignedIpaUrl],
            ['secondaryLabelZh', entry.website.secondaryLabelZh],
            ['secondaryLabelEn', entry.website.secondaryLabelEn],
            ['noteZh', entry.website.noteZh],
            ['noteEn', entry.website.noteEn]
          ]
        : [
            ['id', entry.website.key],
            ['name', entry.website.name],
            ['badgeZh', entry.website.badgeZh],
            ['badgeEn', entry.website.badgeEn],
            ['requirementZh', entry.website.requirementZh],
            ['requirementEn', entry.website.requirementEn],
            ['filename', entry.filename],
            ['size', entry.website.size],
            ['url', entry.url],
            ['noteZh', entry.website.noteZh],
            ['noteEn', entry.website.noteEn]
          ];
    platformSections.push(`    ${websiteKey}: {\n${renderPlatformBlock(entries)}\n    }`);
  }

  const lines = [
    '// SideLantern release metadata.',
    '// Hosted installer binaries are served from Cloudflare R2 (https://dl.sidelantern.com/)',
    '// with GitHub Releases preserved for release notes and historical versions.',
    'window.SIDELANTERN_RELEASE = {',
    formatEntry('version', data.latestTag, '  ') + ',',
    formatEntry('releaseDate', data.releaseDate, '  ') + ',',
    formatEntry('repoUrl', data.repoUrl, '  ') + ',',
    formatEntry('releasesUrl', `${data.repoUrl}/releases/tag/${data.latestTag}`, '  ') + ',',
    formatEntry('allReleasesUrl', `${data.repoUrl}/releases`, '  ') + ',',
    formatEntry('checksumsUrl', data.checksumsUrl, '  ') + ',',
    '  platforms: {',
    platformSections.join(',\n'),
    '  }',
    '};'
  ];

  return `${lines.join('\n')}\n`;
}

function normalizeLineEndings(value) {
  return value.replace(/\r\n/g, '\n');
}

/**
 * Validate `releases.json` and either verify parity (`check: true`) or write `releases.js`.
 *
 * @param {object} [options] Path and mode options.
 * @param {string} [options.jsonPath] Path to `website/releases.json`.
 * @param {string} [options.jsPath] Path to `website/releases.js`.
 * @param {boolean} [options.check] When true, fail if `releases.js` is out of sync instead of writing.
 * @returns {{ ok: boolean, errors: string[], inSync: boolean, wrote: boolean }} Result summary.
 */
export function syncWebsiteReleases({
  jsonPath,
  jsPath,
  check = false
} = {}) {
  const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
  const resolvedJson = jsonPath ?? path.join(repoRoot, 'website', 'releases.json');
  const resolvedJs = jsPath ?? path.join(repoRoot, 'website', 'releases.js');

  let parsed;
  try {
    parsed = JSON.parse(fs.readFileSync(resolvedJson, 'utf8'));
  } catch (error) {
    return {
      ok: false,
      errors: [`Failed to read/parse ${resolvedJson}: ${error.message}`],
      inSync: false,
      wrote: false
    };
  }

  const errors = validateReleasesMetadata(parsed);
  if (errors.length > 0) {
    return { ok: false, errors, inSync: false, wrote: false };
  }

  const expected = renderReleasesJs(parsed);
  const current = fs.existsSync(resolvedJs) ? fs.readFileSync(resolvedJs, 'utf8') : null;
  const inSync = current !== null && normalizeLineEndings(current) === expected;

  if (check) {
    return {
      ok: inSync,
      errors: inSync ? [] : [`${resolvedJs} is out of sync with ${resolvedJson}; run node scripts/sync-website-releases.mjs`],
      inSync,
      wrote: false
    };
  }

  if (!inSync) {
    fs.writeFileSync(resolvedJs, expected, 'utf8');
  }
  return { ok: true, errors: [], inSync, wrote: !inSync };
}

function runCli(argv) {
  let check = false;
  for (const arg of argv) {
    if (arg === '--check') {
      check = true;
    } else {
      console.error(`ERROR: Unknown argument "${arg}". Usage: node scripts/sync-website-releases.mjs [--check]`);
      process.exitCode = 1;
      return;
    }
  }
  const result = syncWebsiteReleases({ check });
  if (!result.ok) {
    for (const error of result.errors) {
      console.error(`ERROR: ${error}`);
    }
    process.exitCode = 1;
    return;
  }
  if (check) {
    console.log('website/releases.json is valid and website/releases.js is in sync.');
  } else if (result.wrote) {
    console.log('Updated website/releases.js from website/releases.json.');
  } else {
    console.log('website/releases.js is already up to date.');
  }
}

const isMain =
  process.argv[1] &&
  fs.existsSync(process.argv[1]) &&
  fs.realpathSync(process.argv[1]) === fs.realpathSync(fileURLToPath(import.meta.url));

if (isMain) {
  runCli(process.argv.slice(2));
}
