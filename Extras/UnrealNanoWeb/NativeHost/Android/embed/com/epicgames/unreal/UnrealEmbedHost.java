// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.

package com.epicgames.unreal;

import android.app.Activity;
import android.app.Application;
import android.content.ComponentCallbacks2;
import android.content.res.Configuration;
import android.os.Bundle;
import android.os.Debug;
import android.os.Handler;
import android.os.Looper;

import java.lang.ref.WeakReference;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Drop-in Unreal-as-a-Library (UEAL) host singleton backed by a Tier 1 Tree-Grown
 * UnrealNano native runtime (< 100 KB).
 *
 * Implements the exact same public API as full-UE Engine/Build/Android/Java/com/epicgames/unreal/UnrealEmbedHost
 * so native Android, Kotlin, React Native, and Expo (expo-unreal-embed) host apps can swap
 * between Tier 2 (full UE C++ shaken .aar) and Tier 1 (Tree-Grown UnrealNano .aar) with zero host code changes.
 */
public final class UnrealEmbedHost {
	public interface MessageListener {
		void onMessage(String target, String method, String payload);
	}

	public interface ReadyListener {
		void onReady();
	}

	/** Optional hook for custom Tier 1 scene apps to handle incoming host messages on the GL thread. */
	public interface HostMessageHandler {
		boolean onHostMessage(String target, String method, String payload);
	}

	private static final int MAX_PENDING_MESSAGES = 128;
	private static final Handler MAIN_HANDLER = new Handler(Looper.getMainLooper());
	private static final CopyOnWriteArrayList<MessageListener> MESSAGE_LISTENERS = new CopyOnWriteArrayList<>();
	private static final CopyOnWriteArrayList<ReadyListener> READY_LISTENERS = new CopyOnWriteArrayList<>();
	private static final Object READY_LOCK = new Object();
	private static final Object DISPATCH_LOCK = new Object();
	private static final ArrayDeque<String[]> PENDING_MESSAGES = new ArrayDeque<>();

	private static final AtomicBoolean ENGINE_STARTED = new AtomicBoolean(false);
	private static final AtomicBoolean ENGINE_READY = new AtomicBoolean(false);
	private static final AtomicBoolean LIFECYCLE_REGISTERED = new AtomicBoolean(false);
	private static final AtomicBoolean NATIVE_INITIALIZED_ONCE = new AtomicBoolean(false);

	private static boolean engineReady = false;
	private static boolean rendererInitialized = false;
	private static volatile WeakReference<Activity> currentHostActivity = new WeakReference<>(null);
	private static volatile WeakReference<UnrealEmbedView> activeView = new WeakReference<>(null);
	private static volatile boolean explicitPaused = false;
	private static volatile double lastFps = 0.0;
	private static volatile double lastFrameMs = 0.0;
	private static volatile HostMessageHandler customMessageHandler = null;
	private static volatile String lastExtraCommandLine = "";

	private static final NanoRuntimeAdapter RUNTIME = NanoRuntimeFactory.create();

	private UnrealEmbedHost() {
	}

	static NanoRuntimeAdapter getRuntime() {
		return RUNTIME;
	}

	public static String getRuntimeKind() {
		return RUNTIME.getRuntimeKind();
	}

	public static int getFeatureMask() {
		return RUNTIME.getFeatureMask();
	}

	public static int getLoadedSideModulesMask() {
		return RUNTIME.getLoadedSideMask();
	}

	public static void setCustomMessageHandler(HostMessageHandler handler) {
		customMessageHandler = handler;
	}

	public static synchronized void ensureStarted(Activity hostActivity) {
		ensureStarted(hostActivity, "");
	}

	public static synchronized void ensureStarted(Activity hostActivity, String extraCommandLine) {
		if (hostActivity == null) {
			throw new IllegalArgumentException("hostActivity must not be null");
		}
		currentHostActivity = new WeakReference<>(hostActivity);
		if (extraCommandLine != null && !extraCommandLine.isEmpty()) {
			lastExtraCommandLine = extraCommandLine;
		}
		registerAppCallbacksIfNeeded(hostActivity.getApplication());
		ENGINE_STARTED.set(true);
	}

	public static synchronized void updateHostActivity(Activity hostActivity) {
		if (hostActivity == null) {
			return;
		}
		currentHostActivity = new WeakReference<>(hostActivity);
		registerAppCallbacksIfNeeded(hostActivity.getApplication());
	}

	public static String getExtraCommandLine() {
		return lastExtraCommandLine;
	}

	public static boolean isStarted() {
		return ENGINE_STARTED.get();
	}

	public static boolean isReady() {
		return ENGINE_READY.get();
	}

	public static void addMessageListener(MessageListener listener) {
		if (listener != null) {
			MESSAGE_LISTENERS.addIfAbsent(listener);
		}
	}

	public static void removeMessageListener(MessageListener listener) {
		if (listener != null) {
			MESSAGE_LISTENERS.remove(listener);
		}
	}

	public static void addReadyListener(ReadyListener listener) {
		if (listener == null) {
			return;
		}
		final boolean shouldNotifyNow;
		synchronized (READY_LOCK) {
			boolean added = READY_LISTENERS.addIfAbsent(listener);
			shouldNotifyNow = added && engineReady;
		}
		if (shouldNotifyNow) {
			MAIN_HANDLER.post(() -> {
				if (READY_LISTENERS.contains(listener)) {
					listener.onReady();
				}
			});
		}
	}

	public static void removeReadyListener(ReadyListener listener) {
		if (listener != null) {
			READY_LISTENERS.remove(listener);
		}
	}

	public static void sendMessage(String target, String method, String payload) {
		final String safeTarget = target != null ? target : "";
		final String safeMethod = method != null ? method : "";
		final String safePayload = payload != null ? payload : "";

		if ("__embed".equalsIgnoreCase(safeTarget)) {
			if (handleBuiltInEmbedMessage(safeMethod, safePayload)) {
				return;
			}
		}

		final UnrealEmbedView view;
		final boolean canDispatchNow;
		synchronized (DISPATCH_LOCK) {
			view = activeView.get();
			canDispatchNow = (view != null && rendererInitialized);
			if (!canDispatchNow) {
				if (PENDING_MESSAGES.size() >= MAX_PENDING_MESSAGES) {
					PENDING_MESSAGES.pollFirst();
				}
				PENDING_MESSAGES.addLast(new String[] { safeTarget, safeMethod, safePayload });
			}
		}
		if (canDispatchNow) {
			view.enqueueOnRenderThread(() -> dispatchMessageOnRenderThread(safeTarget, safeMethod, safePayload));
		}
	}

	private static void dispatchMessageOnRenderThread(String target, String method, String payload) {
		HostMessageHandler custom = customMessageHandler;
		if (custom != null && custom.onHostMessage(target, method, payload)) {
			return;
		}
		RUNTIME.handleMessage(target, method, payload);
	}

	static boolean hasInitializedNativeBefore() {
		return NATIVE_INITIALIZED_ONCE.get();
	}

	static void markNativeContextLost() {
		synchronized (DISPATCH_LOCK) {
			rendererInitialized = false;
		}
	}

	static void markNativeInitializedAndFlushOnRenderThread() {
		NATIVE_INITIALIZED_ONCE.set(true);
		final List<String[]> queued;
		synchronized (DISPATCH_LOCK) {
			rendererInitialized = true;
			if (PENDING_MESSAGES.isEmpty()) {
				return;
			}
			queued = new ArrayList<>(PENDING_MESSAGES);
			PENDING_MESSAGES.clear();
		}
		for (String[] msg : queued) {
			dispatchMessageOnRenderThread(msg[0], msg[1], msg[2]);
		}
	}

	public static synchronized void setRenderingPaused(boolean paused) {
		explicitPaused = paused;
		UnrealEmbedView view = activeView.get();
		if (view != null) {
			view.applyRenderPaused(paused);
		}
	}

	public static boolean isRenderingPaused() {
		return explicitPaused;
	}

	public static void trimMemory() {
		UnrealEmbedView view = activeView.get();
		if (view != null) {
			view.enqueueOnRenderThread(RUNTIME::trimMemory);
		} else {
			RUNTIME.trimMemory();
		}
	}

	static synchronized void registerActiveView(UnrealEmbedView view) {
		activeView = new WeakReference<>(view);
		ENGINE_STARTED.set(true);
		if (view != null) {
			view.applyRenderPaused(explicitPaused);
		}
	}

	static synchronized void unregisterActiveView(UnrealEmbedView view) {
		synchronized (DISPATCH_LOCK) {
			if (activeView.get() == view) {
				activeView = new WeakReference<>(null);
				rendererInitialized = false;
			}
		}
	}

	static void updateFrameStats(double fps, double frameMs) {
		lastFps = fps;
		lastFrameMs = frameMs;
	}

	static void emitMessageToHost(final String target, final String method, final String payload) {
		if (MESSAGE_LISTENERS.isEmpty()) {
			return;
		}
		final String t = target != null ? target : "";
		final String m = method != null ? method : "";
		final String p = payload != null ? payload : "";
		MAIN_HANDLER.post(() -> {
			for (MessageListener listener : MESSAGE_LISTENERS) {
				listener.onMessage(t, m, p);
			}
		});
	}

	static void notifyReady() {
		final List<ReadyListener> snapshot;
		synchronized (READY_LOCK) {
			if (engineReady) {
				return;
			}
			engineReady = true;
			ENGINE_READY.set(true);
			snapshot = new ArrayList<>(READY_LISTENERS);
		}
		MAIN_HANDLER.post(() -> {
			for (ReadyListener listener : snapshot) {
				if (READY_LISTENERS.contains(listener)) {
					listener.onReady();
				}
			}
		});
		emitMessageToHost("__embed", "ready", buildRuntimeMetricsJson());
	}

	static String buildRuntimeMetricsJson() {
		double usedMb = Debug.getNativeHeapAllocatedSize() / (1024.0 * 1024.0);
		return String.format(
			Locale.US,
			"{\"platform\":\"android\",\"tier\":\"TIER_1_NANO_GROWN\",\"runtime\":\"%s\",\"rhi\":\"GLES3\","
				+ "\"fps\":%.1f,\"frameMs\":%.2f,\"usedMB\":%.1f,\"paused\":%s,\"featureMask\":%d,\"sideModulesMask\":%d}",
			RUNTIME.getRuntimeKind(),
			lastFps,
			lastFrameMs,
			usedMb,
			explicitPaused ? "true" : "false",
			RUNTIME.getFeatureMask(),
			RUNTIME.getLoadedSideMask()
		);
	}

	private static boolean handleBuiltInEmbedMessage(String method, String payload) {
		if ("ping".equalsIgnoreCase(method)) {
			emitMessageToHost("__embed", "pong", buildRuntimeMetricsJson());
			return true;
		}
		if ("getMetrics".equalsIgnoreCase(method)) {
			emitMessageToHost("__embed", "metrics", buildRuntimeMetricsJson());
			UnrealEmbedView view = activeView.get();
			if (view != null) {
				view.enqueueOnRenderThread(RUNTIME::emitMetrics);
			}
			return true;
		}
		if ("trimMemory".equalsIgnoreCase(method)) {
			trimMemory();
			emitMessageToHost("__embed", "memoryTrimmed", buildRuntimeMetricsJson());
			return true;
		}
		if ("setPause".equalsIgnoreCase(method)) {
			Boolean parsed = parseStrictBool(payload);
			if (parsed == null) {
				emitMessageToHost("__embed", "error", "{\"method\":\"setPause\",\"error\":\"invalid_boolean_payload\"}");
				return true;
			}
			setRenderingPaused(parsed);
			emitMessageToHost("__embed", "pauseChanged", "{\"paused\":" + (explicitPaused ? "true" : "false") + "}");
			return true;
		}
		return false;
	}

	private static Boolean parseStrictBool(String payload) {
		if (payload == null) {
			return null;
		}
		String t = payload.trim();
		if ("true".equalsIgnoreCase(t) || "1".equals(t)) {
			return Boolean.TRUE;
		}
		if ("false".equalsIgnoreCase(t) || "0".equals(t)) {
			return Boolean.FALSE;
		}
		if (t.startsWith("{") && t.endsWith("}")) {
			String compact = t.replaceAll("\\s+", "");
			if ("{\"paused\":true}".equals(compact)) {
				return Boolean.TRUE;
			}
			if ("{\"paused\":false}".equals(compact)) {
				return Boolean.FALSE;
			}
		}
		return null;
	}

	private static boolean registerAppCallbacksIfNeeded(Application application) {
		if (application == null || !LIFECYCLE_REGISTERED.compareAndSet(false, true)) {
			return false;
		}
		application.registerActivityLifecycleCallbacks(new Application.ActivityLifecycleCallbacks() {
			@Override public void onActivityCreated(Activity activity, Bundle savedInstanceState) {}
			@Override public void onActivityStarted(Activity activity) {}

			@Override
			public void onActivityResumed(Activity activity) {
				if (activity == currentHostActivity.get()) {
					UnrealEmbedView view = activeView.get();
					if (view != null) {
						view.onHostActivityResumed();
					}
				}
			}

			@Override
			public void onActivityPaused(Activity activity) {
				if (activity == currentHostActivity.get()) {
					UnrealEmbedView view = activeView.get();
					if (view != null) {
						view.onHostActivityPaused();
					}
				}
			}

			@Override public void onActivityStopped(Activity activity) {}
			@Override public void onActivitySaveInstanceState(Activity activity, Bundle outState) {}

			@Override
			public void onActivityDestroyed(Activity activity) {
				if (activity == currentHostActivity.get()) {
					currentHostActivity = new WeakReference<>(null);
				}
			}
		});

		application.registerComponentCallbacks(new ComponentCallbacks2() {
			@SuppressWarnings("deprecation")
			@Override
			public void onTrimMemory(int level) {
				if (ENGINE_STARTED.get() && level >= ComponentCallbacks2.TRIM_MEMORY_RUNNING_LOW) {
					trimMemory();
				}
			}

			@Override public void onConfigurationChanged(Configuration newConfig) {}

			@SuppressWarnings("deprecation")
			@Override
			public void onLowMemory() {
				if (ENGINE_STARTED.get()) {
					trimMemory();
				}
			}
		});
		return true;
	}
}
