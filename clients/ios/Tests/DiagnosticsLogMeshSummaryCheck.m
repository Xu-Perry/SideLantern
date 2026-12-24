#import <Foundation/Foundation.h>
#import "SLDiagnosticsLog.h"
#import "SLEasyTierState.h"
#import "TailscaleState.h"
#include <assert.h>

@interface SLDiagnosticsLog (MeshSummaryCheckHooks)
+ (NSString *)buildNetworkMeshSummaryWithActiveProviderId:(nullable NSString *)activeProviderId
                                           activeTargetIP:(nullable NSString *)activeTargetIP
                                        tailscaleEnabled:(BOOL)tailscaleEnabled
                                      tailscaleAvailable:(BOOL)tailscaleAvailable
                                         tailscaleState:(nullable TailscaleState *)tailscaleState
                                       easytierEnabled:(BOOL)easytierEnabled
                                     easytierAvailable:(BOOL)easytierAvailable
                                         easytierState:(nullable SLEasyTierState *)easytierState
                                        easytierNodes:(nullable NSArray<NSString *> *)easytierNodes;
@end

static NSString *SLJSONString(NSDictionary *dict) {
    NSData *data = [NSJSONSerialization dataWithJSONObject:dict options:0 error:nil];
    assert(data != nil);
    NSString *json = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    assert(json.length > 0);
    return json;
}

static NSUInteger SLCountOccurrences(NSString *haystack, NSString *needle) {
    if (needle.length == 0) {
        return 0;
    }
    NSUInteger count = 0;
    NSUInteger location = 0;
    while (location < haystack.length) {
        NSRange range = [haystack rangeOfString:needle
                                        options:0
                                          range:NSMakeRange(location, haystack.length - location)];
        if (range.location == NSNotFound) {
            break;
        }
        count++;
        location = NSMaxRange(range);
    }
    return count;
}

static NSString *SLLineStartingWith(NSString *text, NSString *prefix) {
    for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
        if ([line hasPrefix:prefix]) {
            return line;
        }
    }
    return nil;
}

static NSString *SLLineStartingWithAndContaining(NSString *text, NSString *prefix, NSString *needle) {
    for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
        if ([line hasPrefix:prefix] && [line containsString:needle]) {
            return line;
        }
    }
    return nil;
}

int main(void) {
    @autoreleasepool {
        // 1. Tailscale and EasyTier summary lines include listen port fields and bounded per-peer details.
        NSArray *tsPeerDicts = @[
            @{
                @"id": @"ts-peer-offline",
                @"hostname": @"ts-aaa-offline",
                @"dnsName": @"ts-aaa-offline.tail.ts.net.",
                @"ip": @"100.64.1.9",
                @"os": @"linux",
                @"online": @NO,
                @"isSideLantern": @YES,
                @"connectionMode": @"relay",
                @"relay": @"fra",
                @"basePort": @48001,
            },
            @{
                @"id": @"ts-peer-direct",
                @"hostname": @"direct-host",
                @"dnsName": @"direct-host.tail.ts.net.",
                @"ip": @"100.64.1.3",
                @"os": @"windows",
                @"online": @YES,
                @"isSideLantern": @YES,
                @"connectionMode": @"direct",
                @"relay": @"",
                @"basePort": @47990,
            },
            @{
                @"id": @"ts-peer-relay",
                @"hostname": @"relay-host",
                @"dnsName": @"relay-host.tail.ts.net.",
                @"ip": @"100.64.1.4",
                @"os": @"android",
                @"online": @YES,
                @"isSideLantern": @NO,
                @"connectionMode": @"relay",
                @"relay": @"sin",
            },
        ];
        NSDictionary *tsStateDict = @{
            @"phase": @"running",
            @"ip": @"100.64.1.2",
            @"dnsName": @"self.tail.ts.net.",
            @"hostname": @"iphone",
            @"connectionMode": @"direct",
            @"relay": @"",
            @"listenPort": @45678,
            @"listenPortFallback": @YES,
            @"peers": tsPeerDicts,
        };
        TailscaleState *tsState = [[TailscaleState stateFromJSONString:SLJSONString(tsStateDict)]
                                   stateWithCustomListenPort:42000];
        assert(tsState.customListenPort == 42000);
        assert(tsState.listenPort == 45678);
        assert(tsState.listenPortFallback);
        assert(tsState.peers.count == 3);

        NSArray *etPeerDicts = @[
            @{
                @"id": @"et-peer-offline",
                @"hostname": @"et-aaa-offline",
                @"ip": @"10.126.126.9",
                @"os": @"linux",
                @"online": @NO,
                @"isSideLantern": @YES,
                @"basePort": @49000,
                @"hasDiscoveredBasePort": @YES,
                @"connectionMode": @"relay",
                @"directIpFamily": @"",
                @"relay": @"offline-relay",
                @"rttMs": @200,
            },
            @{
                @"id": @"et-peer-direct",
                @"hostname": @"et-lan-direct",
                @"ip": @"10.126.126.7",
                @"os": @"windows",
                @"online": @YES,
                @"isSideLantern": @YES,
                @"basePort": @50000,
                @"hasDiscoveredBasePort": @YES,
                @"connectionMode": @"direct",
                @"directIpFamily": @"ipv4",
                @"relay": @"",
                @"rttMs": @12,
            },
            @{
                @"id": @"et-peer-relay",
                @"hostname": @"et-wan-relay",
                @"ip": @"10.126.126.8",
                @"os": @"macos",
                @"online": @YES,
                @"isSideLantern": @NO,
                @"connectionMode": @"relay",
                @"directIpFamily": @"",
                @"relay": @"udp-relay",
                @"rttMs": @85,
            },
        ];
        NSDictionary *etStateDict = @{
            @"phase": @"running",
            @"signalingConnected": @YES,
            @"ip": @"10.126.126.4",
            @"hostname": @"iphone-sl-ios",
            @"connectionMode": @"direct",
            @"directIpFamily": @"ipv4",
            @"relay": @"",
            @"listenPort": @12345,
            @"listenPortFallback": @NO,
            @"peers": etPeerDicts,
        };
        SLEasyTierState *etState = [[SLEasyTierState stateFromJSONString:SLJSONString(etStateDict)]
                                    stateWithCustomListenPort:22000];
        assert(etState.customListenPort == 22000);
        assert(etState.listenPort == 12345);
        assert(!etState.listenPortFallback);
        assert(etState.peers.count == 3);
        NSArray<NSString *> *etNodes = @[
            @"tcp://user:nodeSecret@node.example.com:11010?networkSecret=leak",
            @"udp://[240e:1234::1]:11010",
        ];

        NSString *summary = [SLDiagnosticsLog buildNetworkMeshSummaryWithActiveProviderId:@"tailscale"
                                                                           activeTargetIP:@"100.64.1.3"
                                                                        tailscaleEnabled:YES
                                                                      tailscaleAvailable:YES
                                                                         tailscaleState:tsState
                                                                       easytierEnabled:YES
                                                                     easytierAvailable:YES
                                                                         easytierState:etState
                                                                        easytierNodes:etNodes];
        assert([summary containsString:@"=== Network / Mesh Summary ==="]);
        assert([summary containsString:@"SLNetworkRouter: activeProviderId=tailscale, activeTargetIP=100.64.1.3"]);

        NSString *tsLine = SLLineStartingWith(summary, @"Tailscale: ");
        assert(tsLine != nil);
        assert([tsLine containsString:@"enabled=YES"]);
        assert([tsLine containsString:@"available=YES"]);
        assert([tsLine containsString:@"phase=running"]);
        assert([tsLine containsString:@"ip=100.64.1.2"]);
        assert([tsLine containsString:@"connectionMode=direct"]);
        assert([tsLine containsString:@"relay=none"]);
        assert([tsLine containsString:@"customListenPort=42000"]);
        assert([tsLine containsString:@"listenPort=45678"]);
        assert([tsLine containsString:@"listenPortFallback=YES"]);
        assert([tsLine containsString:@"peers=3 (online=2)"]);
        assert(![tsLine containsString:@"customListenPort=0"]);

        NSString *etLine = SLLineStartingWith(summary, @"EasyTier: ");
        assert(etLine != nil);
        assert([etLine containsString:@"enabled=YES"]);
        assert([etLine containsString:@"available=YES"]);
        assert([etLine containsString:@"phase=running"]);
        assert([etLine containsString:@"signalingConnected=YES"]);
        assert([etLine containsString:@"ip=10.126.126.4"]);
        assert([etLine containsString:@"connectionMode=direct"]);
        assert([etLine containsString:@"directIpFamily=ipv4"]);
        assert([etLine containsString:@"relay=none"]);
        assert([etLine containsString:@"customListenPort=22000"]);
        assert([etLine containsString:@"listenPort=12345"]);
        assert([etLine containsString:@"listenPortFallback=NO"]);
        assert([etLine containsString:@"peers=3 (online=2)"]);
        assert([etLine containsString:@"nodes=[node.example.com:11010, [240e:1234::1]:11010]"]);
        assert(![summary containsString:@"nodeSecret"]);
        assert(![summary containsString:@"networkSecret"]);
        assert(![summary containsString:@"leak"]);

        assert(SLCountOccurrences(summary, @"\nTailscalePeer:") == 3);
        assert(SLCountOccurrences(summary, @"\nEasyTierPeer:") == 3);

        NSString *tsDirect = SLLineStartingWithAndContaining(summary, @"TailscalePeer:", @"name=direct-host");
        assert(tsDirect != nil);
        assert([tsDirect containsString:@"ip=100.64.1.3"]);
        assert([tsDirect containsString:@"os=windows"]);
        assert([tsDirect containsString:@"online=YES"]);
        assert([tsDirect containsString:@"sideLantern=YES"]);
        assert([tsDirect containsString:@"basePort=47990"]);
        assert([tsDirect containsString:@"discoveredBasePort=YES"]);
        assert([tsDirect containsString:@"connectionMode=direct"]);
        assert([tsDirect containsString:@"isDirect=YES"]);
        assert([tsDirect containsString:@"relay=none"]);

        NSString *tsRelay = SLLineStartingWithAndContaining(summary, @"TailscalePeer:", @"name=relay-host");
        assert(tsRelay != nil);
        assert([tsRelay containsString:@"ip=100.64.1.4"]);
        assert([tsRelay containsString:@"online=YES"]);
        assert([tsRelay containsString:@"sideLantern=NO"]);
        assert([tsRelay containsString:@"basePort=47989"]);
        assert([tsRelay containsString:@"discoveredBasePort=NO"]);
        assert([tsRelay containsString:@"connectionMode=relay"]);
        assert([tsRelay containsString:@"isDirect=NO"]);
        assert([tsRelay containsString:@"relay=sin"]);

        NSString *tsOffline = SLLineStartingWithAndContaining(summary, @"TailscalePeer:", @"name=ts-aaa-offline");
        assert(tsOffline != nil);
        assert([tsOffline containsString:@"online=NO"]);
        assert([tsOffline containsString:@"connectionMode=relay"]);
        assert([tsOffline containsString:@"relay=fra"]);

        NSString *etDirect = SLLineStartingWithAndContaining(summary, @"EasyTierPeer:", @"name=et-lan-direct");
        assert(etDirect != nil);
        assert([etDirect containsString:@"ip=10.126.126.7"]);
        assert([etDirect containsString:@"online=YES"]);
        assert([etDirect containsString:@"sideLantern=YES"]);
        assert([etDirect containsString:@"basePort=50000"]);
        assert([etDirect containsString:@"discoveredBasePort=YES"]);
        assert([etDirect containsString:@"connectionMode=direct"]);
        assert([etDirect containsString:@"isDirect=YES"]);
        assert([etDirect containsString:@"directIpFamily=ipv4"]);
        assert([etDirect containsString:@"relay=none"]);
        assert([etDirect containsString:@"rttMs=12"]);

        NSString *etRelay = SLLineStartingWithAndContaining(summary, @"EasyTierPeer:", @"name=et-wan-relay");
        assert(etRelay != nil);
        assert([etRelay containsString:@"online=YES"]);
        assert([etRelay containsString:@"basePort=47989"]);
        assert([etRelay containsString:@"discoveredBasePort=NO"]);
        assert([etRelay containsString:@"connectionMode=relay"]);
        assert([etRelay containsString:@"isDirect=NO"]);
        assert([etRelay containsString:@"directIpFamily=none"]);
        assert([etRelay containsString:@"relay=udp-relay"]);
        assert([etRelay containsString:@"rttMs=85"]);

        NSString *etOffline = SLLineStartingWithAndContaining(summary, @"EasyTierPeer:", @"name=et-aaa-offline");
        assert(etOffline != nil);
        assert([etOffline containsString:@"online=NO"]);
        assert([etOffline containsString:@"basePort=49000"]);
        assert([etOffline containsString:@"discoveredBasePort=YES"]);
        assert([etOffline containsString:@"connectionMode=relay"]);
        assert([etOffline containsString:@"relay=offline-relay"]);
        assert([etOffline containsString:@"rttMs=200"]);

        // Online peers must be emitted first even when offline peers sort earlier by name or sideLantern flag.
        NSRange tsDirectRange = [summary rangeOfString:@"name=direct-host"];
        NSRange tsRelayRange = [summary rangeOfString:@"name=relay-host"];
        NSRange tsOfflineRange = [summary rangeOfString:@"name=ts-aaa-offline"];
        assert(tsDirectRange.location != NSNotFound);
        assert(tsRelayRange.location != NSNotFound);
        assert(tsOfflineRange.location != NSNotFound);
        assert(tsDirectRange.location < tsRelayRange.location);
        assert(tsRelayRange.location < tsOfflineRange.location);

        NSRange etDirectRange = [summary rangeOfString:@"name=et-lan-direct"];
        NSRange etRelayRange = [summary rangeOfString:@"name=et-wan-relay"];
        NSRange etOfflineRange = [summary rangeOfString:@"name=et-aaa-offline"];
        assert(etDirectRange.location != NSNotFound);
        assert(etRelayRange.location != NSNotFound);
        assert(etOfflineRange.location != NSNotFound);
        assert(etDirectRange.location < etRelayRange.location);
        assert(etRelayRange.location < etOfflineRange.location);

        // 2. Peer detail lines are bounded to 32 entries with online peers first and a truncation marker.
        NSMutableArray *tsManyPeers = [NSMutableArray array];
        for (NSUInteger i = 0; i < 40; i++) {
            BOOL online = i < 10;
            NSString *name = [NSString stringWithFormat:@"%@-%02lu",
                              online ? @"ts-a-online" : @"ts-z-offline",
                              (unsigned long)i];
            [tsManyPeers addObject:@{
                @"id": [NSString stringWithFormat:@"ts-many-%02lu", (unsigned long)i],
                @"hostname": name,
                @"ip": [NSString stringWithFormat:@"100.64.2.%lu", (unsigned long)(i + 1)],
                @"os": @"ios",
                @"online": @(online),
                @"isSideLantern": @YES,
                @"connectionMode": online ? @"direct" : @"relay",
                @"relay": online ? @"" : @"relay-node",
                @"basePort": @47989,
            }];
        }
        NSDictionary *tsManyStateDict = @{
            @"phase": @"running",
            @"ip": @"100.64.1.2",
            @"connectionMode": @"direct",
            @"relay": @"",
            @"listenPort": @41643,
            @"listenPortFallback": @NO,
            @"peers": tsManyPeers,
        };
        TailscaleState *tsManyState = [TailscaleState stateFromJSONString:SLJSONString(tsManyStateDict)];

        NSMutableArray *etManyPeers = [NSMutableArray array];
        for (NSUInteger i = 0; i < 40; i++) {
            BOOL online = i < 5;
            NSString *name = [NSString stringWithFormat:@"%@-%02lu",
                              online ? @"et-a-online" : @"et-z-offline",
                              (unsigned long)i];
            [etManyPeers addObject:@{
                @"id": [NSString stringWithFormat:@"et-many-%02lu", (unsigned long)i],
                @"hostname": name,
                @"ip": [NSString stringWithFormat:@"10.126.126.%lu", (unsigned long)(i + 1)],
                @"os": @"ios",
                @"online": @(online),
                @"isSideLantern": @YES,
                @"basePort": @47989,
                @"hasDiscoveredBasePort": @YES,
                @"connectionMode": online ? @"direct" : @"relay",
                @"directIpFamily": online ? @"ipv6" : @"",
                @"relay": online ? @"" : @"relay-node",
                @"rttMs": @7,
            }];
        }
        NSDictionary *etManyStateDict = @{
            @"phase": @"running",
            @"signalingConnected": @YES,
            @"ip": @"10.126.126.4",
            @"connectionMode": @"direct",
            @"directIpFamily": @"ipv6",
            @"relay": @"",
            @"listenPort": @11013,
            @"listenPortFallback": @NO,
            @"peers": etManyPeers,
        };
        SLEasyTierState *etManyState = [SLEasyTierState stateFromJSONString:SLJSONString(etManyStateDict)];

        NSString *boundedSummary = [SLDiagnosticsLog buildNetworkMeshSummaryWithActiveProviderId:nil
                                                                                  activeTargetIP:nil
                                                                               tailscaleEnabled:YES
                                                                             tailscaleAvailable:YES
                                                                                tailscaleState:tsManyState
                                                                              easytierEnabled:YES
                                                                            easytierAvailable:YES
                                                                                easytierState:etManyState
                                                                               easytierNodes:nil];
        assert(SLCountOccurrences(boundedSummary, @"\nTailscalePeer:") == 32);
        assert(SLCountOccurrences(boundedSummary, @"\nEasyTierPeer:") == 32);
        assert([boundedSummary containsString:@"Tailscale: enabled=YES, available=YES, phase=running, ip=100.64.1.2, connectionMode=direct, relay=none, customListenPort=0, listenPort=41643, listenPortFallback=NO, peers=40 (online=10)"]);
        assert([boundedSummary containsString:@"EasyTier: enabled=YES, available=YES, phase=running, signalingConnected=YES, ip=10.126.126.4, connectionMode=direct, directIpFamily=ipv6, relay=none, customListenPort=0, listenPort=11013, listenPortFallback=NO, peers=40 (online=5), nodes=[none]"]);
        assert([boundedSummary containsString:@"TailscalePeers: truncated showing=32, total=40, max=32 (online first)"]);
        assert([boundedSummary containsString:@"EasyTierPeers: truncated showing=32, total=40, max=32 (online first)"]);
        assert([boundedSummary containsString:@"name=ts-a-online-00"]);
        assert([boundedSummary containsString:@"name=ts-a-online-09"]);
        assert([boundedSummary containsString:@"name=ts-z-offline-31"]);
        assert(![boundedSummary containsString:@"name=ts-z-offline-32"]);
        assert([boundedSummary containsString:@"name=et-a-online-04"]);
        assert([boundedSummary containsString:@"name=et-z-offline-31"]);
        assert(![boundedSummary containsString:@"name=et-a-online-05"]);
        assert(![boundedSummary containsString:@"name=et-z-offline-32"]);

        // 3. Nil/stopped snapshots fall back to deterministic defaults.
        NSString *emptySummary = [SLDiagnosticsLog buildNetworkMeshSummaryWithActiveProviderId:nil
                                                                               activeTargetIP:nil
                                                                            tailscaleEnabled:NO
                                                                          tailscaleAvailable:NO
                                                                             tailscaleState:nil
                                                                           easytierEnabled:NO
                                                                         easytierAvailable:NO
                                                                             easytierState:nil
                                                                            easytierNodes:nil];
        assert([emptySummary containsString:@"SLNetworkRouter: activeProviderId=none, activeTargetIP=none"]);
        assert([emptySummary containsString:@"Tailscale: enabled=NO, available=NO, phase=stopped, ip=none, connectionMode=none, relay=none, customListenPort=0, listenPort=0, listenPortFallback=NO, peers=0 (online=0)"]);
        assert([emptySummary containsString:@"EasyTier: enabled=NO, available=NO, phase=stopped, signalingConnected=NO, ip=none, connectionMode=none, directIpFamily=none, relay=none, customListenPort=0, listenPort=0, listenPortFallback=NO, peers=0 (online=0), nodes=[none]"]);
        assert(SLCountOccurrences(emptySummary, @"\nTailscalePeer:") == 0);
        assert(SLCountOccurrences(emptySummary, @"\nEasyTierPeer:") == 0);

        // 4. Mesh summary fields stay safe under existing redaction rules (secrets, auth keys, networkSecret, PINs).
        NSDictionary *secretTsStateDict = @{
            @"phase": @"running",
            @"ip": @"100.64.1.2",
            @"connectionMode": @"relay",
            @"relay": @"relay.example:443?networkSecret=topSecretMesh123&password=meshPass456&authKey=tsAuthSecret789",
            @"peers": @[
                @{
                    @"id": @"ts-secret-peer",
                    @"hostname": @"phone pin=4321",
                    @"ip": @"100.64.1.5",
                    @"online": @YES,
                    @"connectionMode": @"relay",
                    @"relay": @"relay.example:443?networkSecret=peerNetSecret111&authKey=peerAuthSecret222",
                },
            ],
        };
        TailscaleState *secretTsState = [TailscaleState stateFromJSONString:SLJSONString(secretTsStateDict)];
        NSDictionary *secretEtStateDict = @{
            @"phase": @"running",
            @"signalingConnected": @YES,
            @"ip": @"10.126.126.4",
            @"connectionMode": @"relay",
            @"relay": @"et-relay.example:443?networkSecret=etRelaySecret333&password=etRelayPass444",
            @"peers": @[
                @{
                    @"id": @"et-secret-peer",
                    @"hostname": @"tv authKey=etAuthSecret555 password=etPeerPass666",
                    @"ip": @"10.126.126.6",
                    @"online": @YES,
                    @"connectionMode": @"relay",
                    @"relay": @"udp-relay?networkSecret=etPeerNetSecret777",
                    @"rttMs": @33,
                },
            ],
        };
        SLEasyTierState *secretEtState = [SLEasyTierState stateFromJSONString:SLJSONString(secretEtStateDict)];
        NSArray<NSString *> *secretNodes = @[
            @"tcp://user:etNodeUserSecret@node.example.com:11010?networkSecret=etNodeNetSecret",
        ];
        NSString *rawSecretSummary = [SLDiagnosticsLog buildNetworkMeshSummaryWithActiveProviderId:@"tailscale"
                                                                                     activeTargetIP:@"100.64.1.3"
                                                                                  tailscaleEnabled:YES
                                                                                tailscaleAvailable:YES
                                                                                   tailscaleState:secretTsState
                                                                                 easytierEnabled:YES
                                                                               easytierAvailable:YES
                                                                                   easytierState:secretEtState
                                                                                  easytierNodes:secretNodes];
        assert(![rawSecretSummary containsString:@"etNodeUserSecret"]);
        assert(![rawSecretSummary containsString:@"etNodeNetSecret"]);

        NSString *redactedSummary = [SLDiagnosticsLog redactLogText:rawSecretSummary];
        assert([[SLDiagnosticsLog redactLogText:redactedSummary] isEqualToString:redactedSummary]);
        NSArray<NSString *> *forbiddenSecrets = @[
            @"topSecretMesh123",
            @"meshPass456",
            @"tsAuthSecret789",
            @"4321",
            @"peerNetSecret111",
            @"peerAuthSecret222",
            @"etRelaySecret333",
            @"etRelayPass444",
            @"etAuthSecret555",
            @"etPeerPass666",
            @"etPeerNetSecret777",
        ];
        for (NSString *secret in forbiddenSecrets) {
            assert(![redactedSummary containsString:secret]);
        }
        assert([redactedSummary containsString:@"networkSecret=[REDACTED]"]);
        assert([redactedSummary containsString:@"password=[REDACTED]"]);
        assert([redactedSummary containsString:@"authKey=[REDACTED]"]);
        assert([redactedSummary containsString:@"pin=[REDACTED]"]);

        // Verify the redaction key additions in JSON and query-style payloads too.
        NSString *jsonSecret = @"{\"authKey\":\"jsonAuthSecret888\",\"networkSecret\":\"jsonNetSecret999\"}";
        NSString *jsonRedacted = [SLDiagnosticsLog redactLogText:jsonSecret];
        assert(![jsonRedacted containsString:@"jsonAuthSecret888"]);
        assert(![jsonRedacted containsString:@"jsonNetSecret999"]);
        assert([jsonRedacted containsString:@"\"authKey\":\"[REDACTED]\""]);
        assert([jsonRedacted containsString:@"\"networkSecret\":\"[REDACTED]\""]);

        puts("DiagnosticsLogMeshSummaryCheck passed!");
    }
    return 0;
}
