#import "SLMeshProvider.h"
#include <arpa/inet.h>

NSInteger const SLMeshDefaultBasePort = 47989;
NSInteger const SLMeshDefaultMtuPacketCap = 1024;
NSInteger const SLRelaySafeBitrateKbps = 6000;
NSInteger const SLPreLaunchDirectWaitTimeoutMs = 1500;
NSInteger const SLMeshMinCustomListenPort = 1024;
NSInteger const SLMeshMaxCustomListenPort = 65535;
NSInteger const SLMeshTailscaleDefaultListenPort = 41643;
NSInteger const SLMeshEasyTierDefaultListenPort = 11013;
NSString *const SLMeshListenPortErrorDomain = @"SideLantern.Mesh";

static NSString *SLMeshListenPortInvalidMessage(void) {
    NSString *localized = NSLocalizedStringFromTable(@"mesh.listen_port.invalid", @"Devices", nil);
    if (localized.length == 0 || [localized isEqualToString:@"mesh.listen_port.invalid"]) {
        return @"Enter an integer port between 1024 and 65535, or leave blank (or enter 0) for the default port.";
    }
    return localized;
}

static NSError *SLMeshInvalidListenPortError(void) {
    return [NSError errorWithDomain:SLMeshListenPortErrorDomain
                               code:400
                           userInfo:@{NSLocalizedDescriptionKey: SLMeshListenPortInvalidMessage()}];
}

BOOL SLValidateCustomListenPort(NSInteger port,
                                NSError * _Nullable * _Nullable error) {
    if (port == 0 || (port >= SLMeshMinCustomListenPort && port <= SLMeshMaxCustomListenPort)) {
        return YES;
    }
    if (error != NULL) {
        *error = SLMeshInvalidListenPortError();
    }
    return NO;
}

BOOL SLValidateCustomListenPortString(NSString * _Nullable rawString,
                                      NSInteger * _Nullable outPort,
                                      NSError * _Nullable * _Nullable error) {
    NSString *trimmed = [rawString stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
    if (trimmed.length == 0) {
        if (outPort != NULL) {
            *outPort = 0;
        }
        return YES;
    }
    NSInteger value = 0;
    for (NSUInteger i = 0; i < trimmed.length; i++) {
        unichar c = [trimmed characterAtIndex:i];
        if (c < '0' || c > '9') {
            if (error != NULL) {
                *error = SLMeshInvalidListenPortError();
            }
            return NO;
        }
        value = value * 10 + (NSInteger)(c - '0');
        if (value > SLMeshMaxCustomListenPort) {
            if (error != NULL) {
                *error = SLMeshInvalidListenPortError();
            }
            return NO;
        }
    }
    if (!SLValidateCustomListenPort(value, error)) {
        return NO;
    }
    if (outPort != NULL) {
        *outPort = value;
    }
    return YES;
}

NSString *SLStripPortFromAddress(NSString * _Nullable addressPortString) {
    if (addressPortString.length == 0) {
        return @"";
    }
    NSString *trimmed = [addressPortString stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if ([trimmed hasPrefix:@"["]) {
        NSRange close = [trimmed rangeOfString:@"]"];
        if (close.location != NSNotFound) {
            return [trimmed substringWithRange:NSMakeRange(1, close.location - 1)];
        }
        return trimmed;
    }
    NSArray<NSString *> *parts = [trimmed componentsSeparatedByString:@":"];
    if (parts.count == 2) {
        return parts.firstObject;
    }
    return trimmed;
}

BOOL SLIsLoopbackAddressString(NSString * _Nullable addressPortString) {
    NSString *host = SLStripPortFromAddress(addressPortString);
    if (host.length == 0) {
        return NO;
    }
    if ([host isEqualToString:@"::1"] || [host.lowercaseString isEqualToString:@"localhost"]) {
        return YES;
    }
    struct in_addr addr;
    if (inet_pton(AF_INET, host.UTF8String, &addr) == 1) {
        uint32_t ip = ntohl(addr.s_addr);
        return (ip & 0xFF000000) == 0x7F000000;
    }
    return NO;
}

BOOL SLIsCGNATAddressString(NSString * _Nullable addressPortString) {
    NSString *host = SLStripPortFromAddress(addressPortString);
    if (host.length == 0) {
        return NO;
    }
    struct in_addr addr;
    if (inet_pton(AF_INET, host.UTF8String, &addr) != 1) {
        return NO;
    }
    uint32_t ip = ntohl(addr.s_addr);
    // 100.64.0.0/10 (RFC 6598, Tailscale CGNAT range)
    return (ip & 0xFFC00000) == 0x64400000;
}

BOOL SLIsTailscaleULAAddressString(NSString * _Nullable address) {
    NSString *host = SLStripPortFromAddress(address).lowercaseString;
    return host.length > 0 && [host hasPrefix:@"fd7a:115c:a1e0:"];
}

BOOL SLIsPrivateLANAddressString(NSString * _Nullable addressPortString) {
    NSString *host = SLStripPortFromAddress(addressPortString);
    if (host.length == 0 || SLIsLoopbackAddressString(host) || SLIsCGNATAddressString(host)) {
        return NO;
    }
    if ([host.lowercaseString hasSuffix:@".local"]) {
        return YES;
    }
    struct in_addr addr;
    if (inet_pton(AF_INET, host.UTF8String, &addr) == 1) {
        uint32_t ip = ntohl(addr.s_addr);
        if ((ip & 0xFF000000) == 0x0A000000) return YES;
        if ((ip & 0xFFF00000) == 0xAC100000) return YES;
        if ((ip & 0xFFFF0000) == 0xC0A80000) return YES;
    }
    return NO;
}

SLRelayBitratePlan SLResolveRelayBitratePlan(NSInteger userRemoteBitrateKbps,
                                             NSString * _Nullable connectionMode) {
    SLRelayBitratePlan plan;
    plan.savedTargetRemoteBitrateKbps = userRemoteBitrateKbps;
    NSString *normalizedMode = connectionMode.lowercaseString ?: @"";
    if ([normalizedMode isEqualToString:@"relay"] && userRemoteBitrateKbps > SLRelaySafeBitrateKbps) {
        plan.effectiveBitrateKbps = MIN(userRemoteBitrateKbps, SLRelaySafeBitrateKbps);
        plan.relayBitrateCapped = YES;
    } else {
        plan.effectiveBitrateKbps = userRemoteBitrateKbps;
        plan.relayBitrateCapped = NO;
    }
    return plan;
}

static BOOL SLMeshIsValidBasePort(NSInteger port) {
    return port >= 1029 && port <= 65514;
}

@implementation SLMeshPeer

- (instancetype)initWithProviderId:(NSString *)providerId
                            peerID:(NSString *)peerID
                          hostname:(NSString *)hostname
                           dnsName:(NSString *)dnsName
                                ip:(NSString *)ip
                                os:(NSString *)os
                            online:(BOOL)online
                     isSideLantern:(BOOL)isSideLantern
                          basePort:(NSInteger)basePort
             hasDiscoveredBasePort:(BOOL)hasDiscoveredBasePort
                    connectionMode:(NSString *)connectionMode
                             relay:(NSString *)relay
                             rttMs:(NSInteger)rttMs
                          uniqueId:(nullable NSString *)uniqueId {
    if ((self = [super init])) {
        _providerId = [providerId copy] ?: @"";
        _peerID = [peerID copy] ?: @"";
        _hostname = [hostname copy] ?: @"";
        _dnsName = [dnsName copy] ?: @"";
        _ip = [ip copy] ?: @"";
        _os = [os copy] ?: @"";
        _online = online;
        _isSideLantern = isSideLantern;
        _hasDiscoveredBasePort = hasDiscoveredBasePort && SLMeshIsValidBasePort(basePort);
        _basePort = SLMeshIsValidBasePort(basePort) ? basePort : SLMeshDefaultBasePort;
        _connectionMode = [connectionMode copy] ?: @"";
        _relay = [relay copy] ?: @"";
        _rttMs = rttMs;
        _uniqueId = [uniqueId copy] ?: @"";
    }
    return self;
}

- (instancetype)initWithProviderId:(NSString *)providerId
                            peerID:(NSString *)peerID
                          hostname:(NSString *)hostname
                           dnsName:(NSString *)dnsName
                                ip:(NSString *)ip
                                os:(NSString *)os
                            online:(BOOL)online
                     isSideLantern:(BOOL)isSideLantern
                          basePort:(NSInteger)basePort
             hasDiscoveredBasePort:(BOOL)hasDiscoveredBasePort
                    connectionMode:(NSString *)connectionMode
                             relay:(NSString *)relay
                             rttMs:(NSInteger)rttMs {
    return [self initWithProviderId:providerId
                             peerID:peerID
                           hostname:hostname
                            dnsName:dnsName
                                 ip:ip
                                 os:os
                             online:online
                      isSideLantern:isSideLantern
                           basePort:basePort
              hasDiscoveredBasePort:hasDiscoveredBasePort
                     connectionMode:connectionMode
                              relay:relay
                              rttMs:rttMs
                           uniqueId:nil];
}

- (NSInteger)resolvedBasePortWithFallback:(NSInteger)fallbackPort {
    if (_hasDiscoveredBasePort) {
        return _basePort;
    }
    if (SLMeshIsValidBasePort(fallbackPort)) {
        return fallbackPort;
    }
    return SLMeshDefaultBasePort;
}

@end

@implementation SLMeshHostBinding

- (instancetype)initWithProviderId:(NSString *)providerId
                            peerIP:(NSString *)peerIP
                            peerID:(nullable NSString *)peerID
                          hostname:(nullable NSString *)hostname
                          basePort:(NSInteger)basePort {
    if ((self = [super init])) {
        _providerId = [providerId copy] ?: @"";
        _peerIP = [peerIP copy] ?: @"";
        _peerID = [peerID copy] ?: @"";
        _hostname = [hostname copy] ?: @"";
        _basePort = SLMeshIsValidBasePort(basePort) ? basePort : SLMeshDefaultBasePort;
    }
    return self;
}

- (NSDictionary<NSString *, id> *)toDictionary {
    return @{
        @"providerId": _providerId,
        @"ip": _peerIP,
        @"peerId": _peerID,
        @"hostname": _hostname,
        @"basePort": @(_basePort),
    };
}

+ (nullable instancetype)fromDictionary:(NSDictionary<NSString *, id> *)dict providerId:(NSString *)providerId {
    if (![dict isKindOfClass:NSDictionary.class]) {
        return nil;
    }
    id rawIp = dict[@"ip"];
    if (![rawIp isKindOfClass:NSString.class] || [(NSString *)rawIp length] == 0) {
        return nil;
    }
    id rawPeerId = dict[@"peerId"];
    id rawHostname = dict[@"hostname"];
    id rawPort = dict[@"basePort"];
    NSInteger port = [rawPort isKindOfClass:NSNumber.class] ? [(NSNumber *)rawPort integerValue] : SLMeshDefaultBasePort;
    return [[SLMeshHostBinding alloc] initWithProviderId:providerId
                                                  peerIP:(NSString *)rawIp
                                                  peerID:[rawPeerId isKindOfClass:NSString.class] ? (NSString *)rawPeerId : @""
                                                hostname:[rawHostname isKindOfClass:NSString.class] ? (NSString *)rawHostname : @""
                                                basePort:port];
}

@end

@implementation SLMeshRouteCandidate

- (instancetype)initWithProviderId:(NSString *)providerId
                              peer:(nullable SLMeshPeer *)peer
                            online:(BOOL)online
                    connectionMode:(nullable NSString *)connectionMode
                             relay:(nullable NSString *)relay
                             rttMs:(NSInteger)rttMs
               relayPreferenceRank:(NSInteger)relayPreferenceRank {
    if ((self = [super init])) {
        _providerId = [providerId copy] ?: @"";
        _peer = peer;
        _online = online;
        _connectionMode = [[connectionMode lowercaseString] copy] ?: @"";
        _relay = [relay copy] ?: @"";
        _rttMs = rttMs;
        _relayPreferenceRank = relayPreferenceRank;
    }
    return self;
}

@end

@implementation SLMeshRouteDecision

- (instancetype)initWithRoute:(SLHostRoute)route
                   providerId:(nullable NSString *)providerId
               connectionMode:(nullable NSString *)connectionMode
                        relay:(nullable NSString *)relay
                         peer:(nullable SLMeshPeer *)peer {
    if ((self = [super init])) {
        _route = route;
        _providerId = providerId.length > 0 ? [providerId copy] : nil;
        _connectionMode = [connectionMode copy] ?: @"";
        _relay = relay.length > 0 ? [relay copy] : nil;
        _peer = peer;
    }
    return self;
}

@end
