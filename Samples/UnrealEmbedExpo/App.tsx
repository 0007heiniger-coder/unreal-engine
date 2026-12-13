// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

import React, { useCallback, useEffect, useRef, useState } from 'react';
import {
  Platform,
  SafeAreaView,
  ScrollView,
  StatusBar as RNStatusBar,
  StyleSheet,
  Text,
  TouchableOpacity,
  View,
} from 'react-native';
import { StatusBar } from 'expo-status-bar';
import { UnrealEmbed, UnrealMessageEvent, UnrealView } from 'expo-unreal-embed';

interface TelemetryState {
  fps: number;
  avgMs: number;
  usedMB: number;
  freeMB: number;
  totalMB: number;
  rhi: string;
  gpu: string;
  resX: number;
  resY: number;
}

function isFiniteNumber(value: unknown): value is number {
  return typeof value === 'number' && Number.isFinite(value);
}

function parseTelemetryPayload(raw: string): TelemetryState | null {
  const parsed: unknown = JSON.parse(raw);
  if (!parsed || typeof parsed !== 'object') {
    return null;
  }
  const rec = parsed as Record<string, unknown>;
  if (
    !isFiniteNumber(rec.fps) ||
    !isFiniteNumber(rec.avgMs) ||
    !isFiniteNumber(rec.usedMB) ||
    !isFiniteNumber(rec.freeMB) ||
    !isFiniteNumber(rec.totalMB) ||
    !isFiniteNumber(rec.resX) ||
    !isFiniteNumber(rec.resY)
  ) {
    return null;
  }
  return {
    fps: rec.fps,
    avgMs: rec.avgMs,
    usedMB: rec.usedMB,
    freeMB: rec.freeMB,
    totalMB: rec.totalMB,
    rhi: typeof rec.rhi === 'string' ? rec.rhi : 'Unknown',
    gpu: typeof rec.gpu === 'string' ? rec.gpu : 'Unknown',
    resX: rec.resX,
    resY: rec.resY,
  };
}

export default function App() {
  const [mounted3D, setMounted3D] = useState(true);
  const [ready, setReady] = useState(false);
  const [paused, setPaused] = useState(false);
  const [anim, setAnim] = useState<'attack' | 'jog' | 'idle'>('attack');
  const [zoom, setZoom] = useState<'close' | 'normal' | 'far'>('normal');
  const [shadows, setShadows] = useState(true);
  const [orbitSpeed, setOrbitSpeed] = useState<number>(1.0);
  const [lastPongMs, setLastPongMs] = useState<number | null>(null);
  const [lastMessage, setLastMessage] = useState<string>('Waiting for UE 5.9 engine boot...');
  const [telemetry, setTelemetry] = useState<TelemetryState | null>(null);
  const pingSentAtQueueRef = useRef<number[]>([]);

  const controlsEnabled = mounted3D && !paused;

  const enqueuePing = useCallback(() => {
    pingSentAtQueueRef.current.push(Date.now());
    UnrealEmbed.ping();
  }, []);

  const handleReady = useCallback(() => {
    setReady(true);
    setLastMessage('UE 5.9 ready! Sending initial ping...');
    console.log('[UE_EMBED_EXPO] READY');
    enqueuePing();
  }, [enqueuePing]);

  const handleMessage = useCallback(
    ({ nativeEvent }: { nativeEvent: UnrealMessageEvent }) => {
      const { target, method, payload } = nativeEvent;
      if (target === 'LowSpecBench' && method === 'telemetry') {
        try {
          const parsed = parseTelemetryPayload(payload);
          if (!parsed) {
            return;
          }
          setTelemetry(parsed);
          console.log(
            `[UE_EMBED_EXPO] TELEMETRY fps=${parsed.fps} ms=${parsed.avgMs} ram=${parsed.usedMB}MB gpu=${parsed.gpu}`
          );
        } catch {
          // ignore malformed telemetry
        }
        return;
      }

      if (target === '__embed' && method === 'pong') {
        const sentAt = pingSentAtQueueRef.current.shift();
        const rtt = sentAt !== undefined ? Math.max(0, Date.now() - sentAt) : 0;
        setLastPongMs(rtt);
        setLastMessage(`Pong from UE 5.9 in ${rtt} ms`);
        console.log(`[UE_EMBED_EXPO] PONG rtt=${rtt}ms payload=${payload}`);
        return;
      }

      if (target === '__embed' && method === 'ready') {
        setReady(true);
        console.log(`[UE_EMBED_EXPO] ENGINE_READY_MSG payload=${payload}`);
        return;
      }

      setLastMessage(`${target}.${method}: ${payload}`);
      console.log(`[UE_EMBED_EXPO] MSG ${target}.${method} ${payload}`);
    },
    []
  );

  // Automatic initial ping fallback if engine was already warm across hot-reload
  useEffect(() => {
    if (UnrealEmbed.isReady()) {
      setReady(true);
      enqueuePing();
    }
  }, [enqueuePing]);

  const selectAnim = (next: 'attack' | 'jog' | 'idle') => {
    if (!controlsEnabled) {
      return;
    }
    setAnim(next);
    UnrealEmbed.postMessage('LowSpecBench', 'setAnimation', next);
  };

  const selectZoom = (next: 'close' | 'normal' | 'far') => {
    if (!controlsEnabled) {
      return;
    }
    setZoom(next);
    UnrealEmbed.postMessage('LowSpecBench', 'setCameraZoom', next);
  };

  const toggleShadows = () => {
    if (!controlsEnabled) {
      return;
    }
    const next = !shadows;
    setShadows(next);
    UnrealEmbed.postMessage('LowSpecBench', 'setShadows', next ? 'true' : 'false');
  };

  const cycleOrbit = () => {
    if (!controlsEnabled) {
      return;
    }
    const next = orbitSpeed === 1.0 ? 0.0 : orbitSpeed === 0.0 ? 2.0 : 1.0;
    setOrbitSpeed(next);
    UnrealEmbed.postMessage('LowSpecBench', 'setOrbitSpeed', String(next));
  };

  const sendPing = () => {
    if (!controlsEnabled) {
      return;
    }
    enqueuePing();
  };

  const triggerTrim = () => {
    if (!controlsEnabled) {
      return;
    }
    UnrealEmbed.trimMemory();
    setLastMessage('Requested UE 5.9 memory trim');
  };

  const togglePaused = () => {
    setPaused((prev) => {
      const next = !prev;
      if (next) {
        pingSentAtQueueRef.current = [];
      }
      return next;
    });
  };

  const toggleMounted = () => {
    setMounted3D((prev) => {
      const next = !prev;
      if (!next) {
        pingSentAtQueueRef.current = [];
      }
      return next;
    });
  };

  const statusLabel = !mounted3D ? 'DETACHED' : paused ? 'PAUSED' : ready ? 'UE 5.9 LIVE' : 'BOOTING';
  const statusBadgeStyle = !mounted3D
    ? styles.badgeDetached
    : paused || !ready
    ? styles.badgePausedOrBoot
    : styles.badgeReady;

  return (
    <View style={styles.root}>
      <StatusBar style="light" />

      {/* Full-bleed 3D Unreal Engine 5.9 viewport rendered behind 2D React Native UI */}
      {mounted3D ? (
        <UnrealView
          style={StyleSheet.absoluteFill}
          paused={paused}
          autoTrimOnDetach={true}
          forwardTouchEvents={true}
          onReady={handleReady}
          onMessage={handleMessage}
        />
      ) : (
        <View style={[StyleSheet.absoluteFill, styles.unmountedBg]}>
          <Text style={styles.unmountedTitle}>3D Viewport Unmounted</Text>
          <Text style={styles.unmountedSub}>
            Unreal Engine rendering is suspended and memory is auto-trimmed while detached. Tap &quot;Mount 3D&quot; to re-attach instantly.
          </Text>
        </View>
      )}

      {/* 2D React Native UI Overlay composited natively on top of UE 5.9 */}
      <SafeAreaView style={styles.overlay} pointerEvents="box-none">
        {/* Top live telemetry pill */}
        <View style={styles.topCard} pointerEvents="box-none">
          <View style={styles.headerRow}>
            <View style={[styles.badge, statusBadgeStyle]}>
              <Text style={styles.badgeText}>{statusLabel}</Text>
            </View>
            <Text style={styles.titleText}>Expo + Unreal-as-a-Library</Text>
          </View>

          <View style={styles.metricsRow}>
            <Text style={styles.metricHighlight}>
              {telemetry ? `${telemetry.fps.toFixed(1)} FPS` : '-- FPS'}
            </Text>
            <Text style={styles.metricSub}>
              {telemetry
                ? `${telemetry.avgMs.toFixed(1)}ms | ${telemetry.usedMB.toFixed(0)} MB RAM | ${telemetry.gpu}`
                : 'Waiting for first frame telemetry...'}
            </Text>
          </View>
        </View>

        {/* Bottom 2D chat bubble + interactive controls */}
        <View style={styles.bottomStack} pointerEvents="box-none">
          <View style={styles.chatBubble}>
            <Text style={styles.chatSender}>2D React Native Overlay ↔ 3D Unreal Bridge</Text>
            <Text style={styles.chatBody} numberOfLines={2}>
              {lastMessage}
              {lastPongMs !== null && !lastMessage.startsWith('Pong from UE 5.9')
                ? `  (Last RTT ${lastPongMs} ms)`
                : ''}
            </Text>
          </View>

          <View style={styles.controlsCard}>
            <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={styles.btnRow}>
              <Chip label="Attack" active={anim === 'attack'} disabled={!controlsEnabled} onPress={() => selectAnim('attack')} />
              <Chip label="Jog" active={anim === 'jog'} disabled={!controlsEnabled} onPress={() => selectAnim('jog')} />
              <Chip label="Idle" active={anim === 'idle'} disabled={!controlsEnabled} onPress={() => selectAnim('idle')} />
              <Chip
                label={`Cam: ${zoom}`}
                active={zoom !== 'normal'}
                disabled={!controlsEnabled}
                onPress={() => selectZoom(zoom === 'normal' ? 'close' : zoom === 'close' ? 'far' : 'normal')}
              />
              <Chip label={`Orbit ${orbitSpeed}x`} active={orbitSpeed === 0} disabled={!controlsEnabled} onPress={cycleOrbit} />
              <Chip label={shadows ? 'Shadows ON' : 'Shadows OFF'} active={!shadows} disabled={!controlsEnabled} onPress={toggleShadows} />
            </ScrollView>

            <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={styles.btnRow}>
              <Chip label="Ping UE" onPress={sendPing} accent disabled={!controlsEnabled} />
              <Chip label="Trim RAM" onPress={triggerTrim} disabled={!controlsEnabled} />
              <Chip label={paused ? 'Resume 3D' : 'Pause 3D'} active={paused} onPress={togglePaused} />
              <Chip
                label={mounted3D ? 'Unmount 3D' : 'Mount 3D'}
                active={!mounted3D}
                onPress={toggleMounted}
              />
            </ScrollView>
          </View>
        </View>
      </SafeAreaView>
    </View>
  );
}

function Chip({
  label,
  onPress,
  active,
  accent,
  disabled,
}: {
  label: string;
  onPress: () => void;
  active?: boolean;
  accent?: boolean;
  disabled?: boolean;
}) {
  return (
    <TouchableOpacity
      onPress={onPress}
      disabled={disabled}
      activeOpacity={0.75}
      style={[
        styles.chip,
        active && styles.chipActive,
        accent && styles.chipAccent,
        disabled && styles.chipDisabled,
      ]}
    >
      <Text style={[styles.chipText, (active || accent) && styles.chipTextActive]}>{label}</Text>
    </TouchableOpacity>
  );
}

const styles = StyleSheet.create({
  root: {
    flex: 1,
    backgroundColor: '#0B1020',
  },
  unmountedBg: {
    backgroundColor: '#101828',
    alignItems: 'center',
    justifyContent: 'center',
    paddingHorizontal: 32,
  },
  unmountedTitle: {
    color: '#F8FAFC',
    fontSize: 22,
    fontWeight: '700',
    marginBottom: 8,
  },
  unmountedSub: {
    color: '#94A3B8',
    fontSize: 14,
    textAlign: 'center',
    lineHeight: 20,
  },
  overlay: {
    flex: 1,
    justifyContent: 'space-between',
    paddingHorizontal: 14,
    paddingTop: Platform.OS === 'android' ? (RNStatusBar.currentHeight ?? 32) + 10 : 12,
    paddingBottom: 14,
  },
  topCard: {
    backgroundColor: 'rgba(11, 16, 32, 0.78)',
    borderRadius: 16,
    paddingHorizontal: 14,
    paddingVertical: 10,
    borderWidth: 1,
    borderColor: 'rgba(148, 163, 184, 0.25)',
  },
  headerRow: {
    flexDirection: 'row',
    alignItems: 'center',
    gap: 8,
    marginBottom: 4,
  },
  badge: {
    paddingHorizontal: 8,
    paddingVertical: 3,
    borderRadius: 999,
  },
  badgeReady: {
    backgroundColor: '#16A34A',
  },
  badgePausedOrBoot: {
    backgroundColor: '#D97706',
  },
  badgeDetached: {
    backgroundColor: '#475569',
  },
  badgeText: {
    color: '#FFFFFF',
    fontSize: 10,
    fontWeight: '800',
    letterSpacing: 0.5,
  },
  titleText: {
    color: '#F8FAFC',
    fontSize: 14,
    fontWeight: '700',
  },
  metricsRow: {
    flexDirection: 'row',
    alignItems: 'baseline',
    gap: 8,
    flexWrap: 'wrap',
  },
  metricHighlight: {
    color: '#4ADE80',
    fontSize: 18,
    fontWeight: '800',
  },
  metricSub: {
    color: '#CBD5E1',
    fontSize: 11,
  },
  bottomStack: {
    gap: 8,
  },
  chatBubble: {
    backgroundColor: 'rgba(15, 23, 42, 0.82)',
    borderRadius: 14,
    paddingHorizontal: 14,
    paddingVertical: 10,
    borderWidth: 1,
    borderColor: 'rgba(99, 102, 241, 0.45)',
  },
  chatSender: {
    color: '#A5B4FC',
    fontSize: 11,
    fontWeight: '700',
    marginBottom: 2,
  },
  chatBody: {
    color: '#F1F5F9',
    fontSize: 13,
    lineHeight: 18,
  },
  controlsCard: {
    backgroundColor: 'rgba(11, 16, 32, 0.82)',
    borderRadius: 16,
    paddingVertical: 10,
    paddingHorizontal: 8,
    gap: 8,
    borderWidth: 1,
    borderColor: 'rgba(148, 163, 184, 0.22)',
  },
  btnRow: {
    flexDirection: 'row',
    gap: 8,
    paddingHorizontal: 4,
  },
  chip: {
    backgroundColor: 'rgba(51, 65, 85, 0.85)',
    paddingHorizontal: 13,
    paddingVertical: 8,
    borderRadius: 10,
    borderWidth: 1,
    borderColor: 'rgba(148, 163, 184, 0.25)',
  },
  chipActive: {
    backgroundColor: '#2563EB',
    borderColor: '#60A5FA',
  },
  chipAccent: {
    backgroundColor: '#7C3AED',
    borderColor: '#A78BFA',
  },
  chipDisabled: {
    opacity: 0.45,
  },
  chipText: {
    color: '#E2E8F0',
    fontSize: 12,
    fontWeight: '600',
  },
  chipTextActive: {
    color: '#FFFFFF',
    fontWeight: '700',
  },
});
