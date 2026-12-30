'use strict';

(() => {
  const INVITE_TOKEN_PREFIX = 'sl-et://v1/';
  const MAX_NETWORK_NAME_LENGTH = 64;
  const MAX_NETWORK_SECRET_LENGTH = 128;
  const CONTROL_CHARS = /[\x00-\x1f\x7f]/;
  const BASE64URL_PATTERN = /^[A-Za-z0-9_-]+$/;

  function encodeBase64Url(text) {
    const bytes = new TextEncoder().encode(text);
    let binary = '';
    for (const byte of bytes) binary += String.fromCharCode(byte);
    return btoa(binary).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/g, '');
  }

  function decodeBase64Url(body) {
    if (!BASE64URL_PATTERN.test(body)) throw new Error('invalid token encoding');
    const padded = body.replace(/-/g, '+').replace(/_/g, '/') + '='.repeat((4 - (body.length % 4)) % 4);
    const binary = atob(padded);
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i += 1) bytes[i] = binary.charCodeAt(i);
    return new TextDecoder().decode(bytes);
  }

  function normalizePeers(peers) {
    const items = Array.isArray(peers) ? peers : String(peers ?? '').split(/[\r\n,]+/);
    const seen = new Set();
    const normalized = [];
    for (const item of items) {
      const value = String(item ?? '').trim();
      if (!value || seen.has(value)) continue;
      seen.add(value);
      normalized.push(value);
    }
    return normalized;
  }

  function isValidNetworkName(value) {
    return typeof value === 'string'
      && value.length > 0
      && value.length <= MAX_NETWORK_NAME_LENGTH
      && !CONTROL_CHARS.test(value);
  }

  function isValidNetworkSecret(value) {
    return typeof value === 'string'
      && value.length > 0
      && value.length <= MAX_NETWORK_SECRET_LENGTH
      && !CONTROL_CHARS.test(value);
  }

  function encodeEasyTierToken({ networkName, networkSecret, peers } = {}) {
    const n = String(networkName ?? '').trim();
    const s = String(networkSecret ?? '').trim();
    if (!isValidNetworkName(n)) throw new Error('invalid network name');
    if (!isValidNetworkSecret(s)) throw new Error('invalid network secret');
    const normalizedPeers = normalizePeers(peers);
    if (normalizedPeers.length === 0) throw new Error('missing peers');
    return `${INVITE_TOKEN_PREFIX}${encodeBase64Url(JSON.stringify({ n, s, p: normalizedPeers }))}`;
  }

  function decodeEasyTierToken(rawToken) {
    const trimmed = String(rawToken ?? '').trim();
    if (!trimmed.startsWith(INVITE_TOKEN_PREFIX)) throw new Error('invalid token prefix');
    const body = trimmed.slice(INVITE_TOKEN_PREFIX.length);
    if (!body) throw new Error('invalid token body');
    const parsed = JSON.parse(decodeBase64Url(body));
    if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) {
      throw new Error('invalid token payload');
    }
    const networkName = String(parsed.n ?? '').trim();
    const networkSecret = String(parsed.s ?? '').trim();
    if (!isValidNetworkName(networkName)) throw new Error('invalid network name');
    if (!isValidNetworkSecret(networkSecret)) throw new Error('invalid network secret');
    return {
      networkName,
      networkSecret,
      peers: Array.isArray(parsed.p) ? normalizePeers(parsed.p) : []
    };
  }

  const api = {
    INVITE_TOKEN_PREFIX,
    MAX_NETWORK_NAME_LENGTH,
    MAX_NETWORK_SECRET_LENGTH,
    encodeEasyTierToken,
    decodeEasyTierToken,
    normalizePeers,
    isValidNetworkName,
    isValidNetworkSecret
  };

  if (typeof module === 'object' && module.exports) module.exports = api;
  else window.sideLanternEasyTierToken = api;
})();
