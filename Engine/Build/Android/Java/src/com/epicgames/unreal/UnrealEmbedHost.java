// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

package com.epicgames.unreal;

import android.app.Activity;
import android.app.Application;
import android.content.ComponentCallbacks2;
import android.content.res.Configuration;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.MotionEvent;
import android.view.Surface;

import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Generic singleton runtime host for embedding Unreal Engine as an Android Library (.aar)
 * inside any host Android, React Native, Expo, Flutter, or Jetpack Compose application.
 *
 * Lifecycle design:
 *  - Engine initializes once per process (init-once) on dedicated EventWorker + AndroidMain threads.
 *  - Individual UnrealEmbedView instances attach/detach their SurfaceView dynamically without
 *    destroying GEngine, RHI contexts, shaders, or loaded assets.
 *  - Host Activity lifecycle and trim-memory events are observed automatically via Application
 *    callbacks so host apps do not need to subclass NativeActivity or GameActivity.
 */
public final class UnrealEmbedHost {
	public interface MessageListener {
		void onMessage(String target, String method, String payload);
	}

	public interface ReadyListener {
		void onReady();
	}

	private static final int LIFECYCLE_START = 0;
	private static final int LIFECYCLE_RESUME = 1;
	private static final int LIFECYCLE_PAUSE = 2;
	private static final int LIFECYCLE_STOP = 3;
	private static final int LIFECYCLE_GAINED_FOCUS = 4;
	private static final int LIFECYCLE_LOST_FOCUS = 5;
	private static final int LIFECYCLE_LOW_MEMORY = 6;

	private static final Handler MAIN_HANDLER = new Handler(Looper.getMainLooper());
	private static final CopyOnWriteArrayList<MessageListener> MESSAGE_LISTENERS = new CopyOnWriteArrayList<>();
	private static final CopyOnWriteArrayList<ReadyListener> READY_LISTENERS = new CopyOnWriteArrayList<>();
	private static final Object READY_LOCK = new Object();

	private static final AtomicBoolean ENGINE_STARTED = new AtomicBoolean(false);
	private static final AtomicBoolean ENGINE_READY = new AtomicBoolean(false);
	private static final AtomicBoolean LIFECYCLE_REGISTERED = new AtomicBoolean(false);
	private static final Set<Integer> RESUMED_ACTIVITY_IDS = Collections.newSetFromMap(new ConcurrentHashMap<>());

	private static boolean engineReady = false;
	private static volatile WeakReference<Activity> currentHostActivity = new WeakReference<>(null);
	private static volatile WeakReference<UnrealEmbedView> activeView = new WeakReference<>(null);
	private static volatile boolean hostResumed = false;
	private static volatile boolean explicitPaused = false;
	private static boolean nativeRenderActive = false;

	private UnrealEmbedHost() {
	}

	/**
	 * Single source of truth for effective Unreal rendering/ticking state on Android.
	 * Must be called while holding the UnrealEmbedHost class monitor.
	 */
	private static void syncRenderStateLocked() {
		if (!ENGINE_STARTED.get()) {
			nativeRenderActive = false;
			return;
		}
		final boolean shouldRender = hostResumed && (activeView.get() != null) && !explicitPaused;
		if (shouldRender == nativeRenderActive) {
			return;
		}
		nativeRenderActive = shouldRender;
		if (shouldRender) {
			nativeOnHostLifecycle(LIFECYCLE_RESUME);
			nativeOnHostLifecycle(LIFECYCLE_GAINED_FOCUS);
		} else {
			nativeOnHostLifecycle(LIFECYCLE_LOST_FOCUS);
			nativeOnHostLifecycle(LIFECYCLE_PAUSE);
		}
	}

	private static void bindHostActivityLocked(Activity hostActivity) {
		final boolean justRegistered = registerAppCallbacksIfNeeded(hostActivity.getApplication());
		final int activityId = System.identityHashCode(hostActivity);
		if (justRegistered && !hostActivity.isFinishing() && !hostActivity.isDestroyed()) {
			// On cold boot the Activity calling ensureStarted() is typically already resumed before callbacks were installed.
			RESUMED_ACTIVITY_IDS.add(activityId);
		}
		currentHostActivity = new WeakReference<>(hostActivity);
		hostResumed = RESUMED_ACTIVITY_IDS.contains(activityId);
	}

	/**
	 * Boots the embedded Unreal Engine runtime if not already running.
	 * Safe to call repeatedly from any host Activity or UnrealEmbedView.
	 */
	public static synchronized void ensureStarted(Activity hostActivity) {
		ensureStarted(hostActivity, "");
	}

	public static synchronized void ensureStarted(Activity hostActivity, String extraCommandLine) {
		if (hostActivity == null) {
			throw new IllegalArgumentException("hostActivity must not be null");
		}

		bindHostActivityLocked(hostActivity);

		// Initialize GameActivity compatibility shim and load libUnreal.so (JNI_OnLoad registers natives).
		GameActivity shim = GameActivity.initForEmbedded(hostActivity);
		if (shim == null) {
			return;
		}

		if (!ENGINE_STARTED.get()) {
			boolean started = nativeStartEngine(hostActivity, extraCommandLine != null ? extraCommandLine : "");
			if (!started) {
				return;
			}
			ENGINE_STARTED.set(true);
			nativeRenderActive = false;
			nativeOnHostLifecycle(LIFECYCLE_START);
			syncRenderStateLocked();
		} else {
			nativeUpdateHostActivity(hostActivity);
			syncRenderStateLocked();
		}
	}

	public static synchronized void updateHostActivity(Activity hostActivity) {
		if (hostActivity == null) {
			return;
		}
		bindHostActivityLocked(hostActivity);
		if (GameActivity.Get() != null) {
			GameActivity.Get().rebindHostActivity(hostActivity);
		}
		if (ENGINE_STARTED.get()) {
			nativeUpdateHostActivity(hostActivity);
			syncRenderStateLocked();
		}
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

	/** Send a bidirectional message (typically JSON payload) from the host app into Unreal. */
	public static void sendMessage(String target, String method, String payload) {
		if (!ENGINE_STARTED.get()) {
			return;
		}
		nativeSendMessageToUnreal(
			target != null ? target : "",
			method != null ? method : "",
			payload != null ? payload : "");
	}

	/** Pause or resume Unreal ticking/rendering without destroying the engine or loaded scene. */
	public static synchronized void setRenderingPaused(boolean paused) {
		explicitPaused = paused;
		if (!ENGINE_STARTED.get()) {
			return;
		}
		syncRenderStateLocked();
		nativeSetRenderingPaused(paused);
	}

	/** Trigger Unreal GC and allocator trim (recommended when unmounting/backgrounding the 3D view). */
	public static void trimMemory() {
		if (ENGINE_STARTED.get()) {
			nativeTrimMemory();
		}
	}

	// --- Package-internal hooks used by UnrealEmbedView ---

	static synchronized boolean attachSurface(UnrealEmbedView view, Surface surface, int width, int height) {
		if (!ENGINE_STARTED.get() || surface == null || !surface.isValid()) {
			return false;
		}
		activeView = new WeakReference<>(view);
		nativeOnSurfaceCreated(surface, Math.max(1, width), Math.max(1, height));
		syncRenderStateLocked();
		return true;
	}

	static void resizeSurface(UnrealEmbedView view, int width, int height) {
		if (!ENGINE_STARTED.get() || width <= 0 || height <= 0) {
			return;
		}
		if (activeView.get() == view) {
			nativeOnSurfaceChanged(width, height);
		}
	}

	static synchronized void detachSurface(UnrealEmbedView view, boolean autoTrimMemory) {
		if (!ENGINE_STARTED.get()) {
			return;
		}
		if (activeView.get() == view) {
			if (autoTrimMemory) {
				nativeTrimMemory();
			}
			// Blocks synchronously until EventWorker + RHI detach from the Surface.
			nativeOnSurfaceDestroyed();
			activeView = new WeakReference<>(null);
			// Suspend GameThread ticks while no SurfaceView is mounted.
			syncRenderStateLocked();
		}
	}

	static void dispatchTouchEvent(MotionEvent event, int viewWidth, int viewHeight) {
		dispatchTouchEvent(event, viewWidth, viewHeight, 0, 0);
	}

	static void dispatchTouchEvent(MotionEvent event, int contentWidth, int contentHeight, int offsetX, int offsetY) {
		if (!ENGINE_STARTED.get() || event == null || contentWidth <= 0 || contentHeight <= 0) {
			return;
		}
		final int actionMasked = event.getActionMasked();
		switch (actionMasked) {
			case MotionEvent.ACTION_DOWN:
			case MotionEvent.ACTION_POINTER_DOWN: {
				int idx = event.getActionIndex();
				nativeOnTouchEvent(event.getPointerId(idx), 0, event.getX(idx) - offsetX, event.getY(idx) - offsetY, contentWidth, contentHeight);
				break;
			}
			case MotionEvent.ACTION_MOVE: {
				int count = event.getPointerCount();
				for (int i = 0; i < count; i++) {
					nativeOnTouchEvent(event.getPointerId(i), 1, event.getX(i) - offsetX, event.getY(i) - offsetY, contentWidth, contentHeight);
				}
				break;
			}
			case MotionEvent.ACTION_UP:
			case MotionEvent.ACTION_POINTER_UP: {
				int idx = event.getActionIndex();
				nativeOnTouchEvent(event.getPointerId(idx), 2, event.getX(idx) - offsetX, event.getY(idx) - offsetY, contentWidth, contentHeight);
				break;
			}
			case MotionEvent.ACTION_CANCEL: {
				int count = event.getPointerCount();
				for (int i = 0; i < count; i++) {
					nativeOnTouchEvent(event.getPointerId(i), 3, event.getX(i) - offsetX, event.getY(i) - offsetY, contentWidth, contentHeight);
				}
				break;
			}
			default:
				break;
		}
	}

	static void cancelActiveTouches(Collection<Integer> pointerIds, int viewWidth, int viewHeight) {
		if (!ENGINE_STARTED.get() || pointerIds == null || pointerIds.isEmpty()) {
			return;
		}
		final int w = Math.max(1, viewWidth);
		final int h = Math.max(1, viewHeight);
		for (Integer pointerId : pointerIds) {
			if (pointerId != null) {
				nativeOnTouchEvent(pointerId, 3, 0.0f, 0.0f, w, h);
			}
		}
	}

	private static boolean registerAppCallbacksIfNeeded(Application application) {
		if (application == null || !LIFECYCLE_REGISTERED.compareAndSet(false, true)) {
			return false;
		}

		application.registerActivityLifecycleCallbacks(new Application.ActivityLifecycleCallbacks() {
			@Override
			public void onActivityCreated(Activity activity, Bundle savedInstanceState) {
			}

			@Override
			public void onActivityStarted(Activity activity) {
				synchronized (UnrealEmbedHost.class) {
					if (activity == currentHostActivity.get() && ENGINE_STARTED.get()) {
						nativeOnHostLifecycle(LIFECYCLE_START);
					}
				}
			}

			@Override
			public void onActivityResumed(Activity activity) {
				RESUMED_ACTIVITY_IDS.add(System.identityHashCode(activity));
				synchronized (UnrealEmbedHost.class) {
					if (activity == currentHostActivity.get()) {
						hostResumed = true;
						syncRenderStateLocked();
					}
				}
			}

			@Override
			public void onActivityPaused(Activity activity) {
				RESUMED_ACTIVITY_IDS.remove(System.identityHashCode(activity));
				synchronized (UnrealEmbedHost.class) {
					if (activity == currentHostActivity.get()) {
						hostResumed = false;
						syncRenderStateLocked();
					}
				}
			}

			@Override
			public void onActivityStopped(Activity activity) {
				synchronized (UnrealEmbedHost.class) {
					if (activity == currentHostActivity.get() && ENGINE_STARTED.get()) {
						nativeOnHostLifecycle(LIFECYCLE_STOP);
					}
				}
			}

			@Override
			public void onActivitySaveInstanceState(Activity activity, Bundle outState) {
			}

			@Override
			public void onActivityDestroyed(Activity activity) {
				RESUMED_ACTIVITY_IDS.remove(System.identityHashCode(activity));
				synchronized (UnrealEmbedHost.class) {
					if (activity == currentHostActivity.get()) {
						currentHostActivity = new WeakReference<>(null);
						hostResumed = false;
						GameActivity ga = GameActivity.Get();
						if (ga != null) {
							ga.clearHostActivity(activity);
						}
						if (ENGINE_STARTED.get()) {
							nativeUpdateHostActivity(null);
							syncRenderStateLocked();
						}
					}
				}
			}
		});

		application.registerComponentCallbacks(new ComponentCallbacks2() {
			@Override
			public void onTrimMemory(int level) {
				if (ENGINE_STARTED.get() && level >= ComponentCallbacks2.TRIM_MEMORY_RUNNING_LOW) {
					nativeTrimMemory();
					if (level >= ComponentCallbacks2.TRIM_MEMORY_COMPLETE) {
						nativeOnHostLifecycle(LIFECYCLE_LOW_MEMORY);
					}
				}
			}

			@Override
			public void onConfigurationChanged(Configuration newConfig) {
			}

			@Override
			public void onLowMemory() {
				if (ENGINE_STARTED.get()) {
					nativeTrimMemory();
					nativeOnHostLifecycle(LIFECYCLE_LOW_MEMORY);
				}
			}
		});
		return true;
	}

	// --- JNI callbacks invoked from C++ (LaunchAndroid.cpp) ---

	@SuppressWarnings("unused")
	public static void onUnrealMessage(final String target, final String method, final String payload) {
		if (MESSAGE_LISTENERS.isEmpty()) {
			return;
		}
		MAIN_HANDLER.post(() -> {
			for (MessageListener listener : MESSAGE_LISTENERS) {
				listener.onMessage(target, method, payload);
			}
		});
	}

	@SuppressWarnings("unused")
	public static void onUnrealReady() {
		final List<ReadyListener> snapshot;
		synchronized (READY_LOCK) {
			if (engineReady) {
				return;
			}
			engineReady = true;
			ENGINE_READY.set(true);
			snapshot = new ArrayList<>(READY_LISTENERS);
		}
		if (snapshot.isEmpty()) {
			return;
		}
		MAIN_HANDLER.post(() -> {
			for (ReadyListener listener : snapshot) {
				if (READY_LISTENERS.contains(listener)) {
					listener.onReady();
				}
			}
		});
	}

	@SuppressWarnings("unused")
	public static void onNativePauseRequested(final boolean paused) {
		// Dispatch onto the main looper to avoid lock inversion with UI-thread detachSurface().
		MAIN_HANDLER.post(() -> {
			synchronized (UnrealEmbedHost.class) {
				explicitPaused = paused;
				syncRenderStateLocked();
			}
		});
	}

	@SuppressWarnings("unused")
	public static void onUnrealExited() {
		synchronized (READY_LOCK) {
			engineReady = false;
			ENGINE_READY.set(false);
		}
		synchronized (UnrealEmbedHost.class) {
			ENGINE_STARTED.set(false);
			nativeRenderActive = false;
			activeView = new WeakReference<>(null);
		}
	}

	// --- Native methods dynamically registered in JNI_OnLoad (LaunchAndroid.cpp) ---

	private static native boolean nativeStartEngine(Activity hostActivity, String extraCommandLine);
	private static native void nativeUpdateHostActivity(Activity hostActivity);
	private static native void nativeOnSurfaceCreated(Surface surface, int width, int height);
	private static native void nativeOnSurfaceChanged(int width, int height);
	private static native void nativeOnSurfaceDestroyed();
	private static native void nativeOnHostLifecycle(int lifecycleCmd);
	private static native void nativeOnTouchEvent(int pointerId, int action, float x, float y, int viewWidth, int viewHeight);
	private static native void nativeSendMessageToUnreal(String target, String method, String payload);
	private static native void nativeTrimMemory();
	private static native void nativeSetRenderingPaused(boolean paused);
}
