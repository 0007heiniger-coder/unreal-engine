// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

package com.epicgames.unreal;

import android.app.Activity;
import android.content.Context;
import android.content.ContextWrapper;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.ViewGroup;
import android.widget.FrameLayout;

import java.util.HashSet;
import java.util.Set;

/**
 * Drop-in Android View hosting an embedded Unreal Engine 3D viewport inside any host
 * ViewGroup (Native Android, React Native / Expo, Flutter, Jetpack Compose).
 *
 * Uses a SurfaceView inside a FrameLayout so 2D host UI overlays (chat bubbles, HUDs,
 * buttons, sheets) composite natively on top of the 3D scene with zero texture copy.
 */
public class UnrealEmbedView extends FrameLayout implements SurfaceHolder.Callback {
	private final SurfaceView surfaceView;
	private java.lang.ref.WeakReference<Activity> explicitHostActivity = new java.lang.ref.WeakReference<>(null);
	private String extraCommandLine = "";
	private boolean autoTrimOnDetach = true;
	private boolean forwardTouchEvents = true;
	private boolean surfaceAttached = false;
	private SurfaceHolder pendingSurfaceHolder = null;
	private final Set<Integer> activeTouchPointerIds = new HashSet<>();
	private UnrealEmbedHost.MessageListener viewMessageListener = null;
	private UnrealEmbedHost.ReadyListener viewReadyListener = null;

	public UnrealEmbedView(Context context) {
		this(context, null, 0);
	}

	public UnrealEmbedView(Context context, AttributeSet attrs) {
		this(context, attrs, 0);
	}

	public UnrealEmbedView(Context context, AttributeSet attrs, int defStyleAttr) {
		super(context, attrs, defStyleAttr);

		surfaceView = new SurfaceView(context);
		surfaceView.getHolder().setFormat(PixelFormat.RGBA_8888);
		surfaceView.getHolder().addCallback(this);

		FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
			ViewGroup.LayoutParams.MATCH_PARENT,
			ViewGroup.LayoutParams.MATCH_PARENT);
		addView(surfaceView, lp);
	}

	public SurfaceView getSurfaceView() {
		return surfaceView;
	}

	public void setHostActivity(Activity activity) {
		this.explicitHostActivity = new java.lang.ref.WeakReference<>(activity);
		if (activity != null && isAttachedToWindow()) {
			UnrealEmbedHost.ensureStarted(activity, extraCommandLine);
			if (!surfaceAttached && pendingSurfaceHolder != null) {
				tryAttachSurface(pendingSurfaceHolder, 0, 0);
			}
		}
	}

	public void setExtraCommandLine(String cmdLine) {
		this.extraCommandLine = (cmdLine != null) ? cmdLine : "";
	}

	public void setAutoTrimOnDetach(boolean enabled) {
		this.autoTrimOnDetach = enabled;
	}

	public void setForwardTouchEvents(boolean enabled) {
		if (this.forwardTouchEvents && !enabled) {
			cancelActiveTouches();
		}
		this.forwardTouchEvents = enabled;
	}

	public void setMessageListener(UnrealEmbedHost.MessageListener listener) {
		if (viewMessageListener != null) {
			UnrealEmbedHost.removeMessageListener(viewMessageListener);
		}
		viewMessageListener = listener;
		if (viewMessageListener != null && isAttachedToWindow()) {
			UnrealEmbedHost.addMessageListener(viewMessageListener);
		}
	}

	public void setReadyListener(UnrealEmbedHost.ReadyListener listener) {
		if (viewReadyListener != null) {
			UnrealEmbedHost.removeReadyListener(viewReadyListener);
		}
		viewReadyListener = listener;
		if (viewReadyListener != null && isAttachedToWindow()) {
			UnrealEmbedHost.addReadyListener(viewReadyListener);
		}
	}

	public void postMessage(String target, String method, String payload) {
		UnrealEmbedHost.sendMessage(target, method, payload);
	}

	public void setPaused(boolean paused) {
		UnrealEmbedHost.setRenderingPaused(paused);
	}

	public void trimMemory() {
		UnrealEmbedHost.trimMemory();
	}

	@Override
	protected void onAttachedToWindow() {
		super.onAttachedToWindow();
		if (viewMessageListener != null) {
			UnrealEmbedHost.addMessageListener(viewMessageListener);
		}
		if (viewReadyListener != null) {
			UnrealEmbedHost.addReadyListener(viewReadyListener);
		}
		Activity hostActivity = resolveActivity(getContext());
		if (hostActivity != null) {
			UnrealEmbedHost.ensureStarted(hostActivity, extraCommandLine);
		}
		if (!surfaceAttached && pendingSurfaceHolder != null) {
			tryAttachSurface(pendingSurfaceHolder, 0, 0);
		}
	}

	@Override
	protected void onDetachedFromWindow() {
		cancelActiveTouches();
		if (surfaceAttached) {
			surfaceAttached = false;
			UnrealEmbedHost.detachSurface(this, autoTrimOnDetach);
		}
		if (viewMessageListener != null) {
			UnrealEmbedHost.removeMessageListener(viewMessageListener);
		}
		if (viewReadyListener != null) {
			UnrealEmbedHost.removeReadyListener(viewReadyListener);
		}
		super.onDetachedFromWindow();
	}

	private void tryAttachSurface(SurfaceHolder holder, int explicitWidth, int explicitHeight) {
		if (surfaceAttached || holder == null) {
			return;
		}
		Surface surface = holder.getSurface();
		if (surface == null || !surface.isValid()) {
			return;
		}
		Activity hostActivity = resolveActivity(getContext());
		if (hostActivity != null) {
			UnrealEmbedHost.ensureStarted(hostActivity, extraCommandLine);
		}
		if (!UnrealEmbedHost.isStarted()) {
			return;
		}
		int w = explicitWidth;
		int h = explicitHeight;
		if (w <= 1 || h <= 1) {
			Rect frame = holder.getSurfaceFrame();
			if (frame != null && frame.width() > 1 && frame.height() > 1) {
				w = frame.width();
				h = frame.height();
			}
		}
		if (w <= 1 || h <= 1) {
			int sw = surfaceView.getWidth() > 0 ? surfaceView.getWidth() : getWidth();
			int sh = surfaceView.getHeight() > 0 ? surfaceView.getHeight() : getHeight();
			if (sw > 0 && sh > 0) {
				w = sw;
				h = sh;
			}
		}
		w = Math.max(1, w);
		h = Math.max(1, h);
		if (UnrealEmbedHost.attachSurface(this, surface, w, h)) {
			surfaceAttached = true;
		}
	}

	private void cancelActiveTouches() {
		if (!activeTouchPointerIds.isEmpty()) {
			int contentW = Math.max(1, getWidth() - getPaddingLeft() - getPaddingRight());
			int contentH = Math.max(1, getHeight() - getPaddingTop() - getPaddingBottom());
			UnrealEmbedHost.cancelActiveTouches(activeTouchPointerIds, contentW, contentH);
			activeTouchPointerIds.clear();
		}
	}

	@Override
	public void surfaceCreated(SurfaceHolder holder) {
		pendingSurfaceHolder = holder;
		tryAttachSurface(holder, 0, 0);
	}

	@Override
	public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
		pendingSurfaceHolder = holder;
		if (width > 0 && height > 0) {
			if (!surfaceAttached) {
				tryAttachSurface(holder, width, height);
			} else {
				UnrealEmbedHost.resizeSurface(this, width, height);
			}
		}
	}

	@Override
	public void surfaceDestroyed(SurfaceHolder holder) {
		pendingSurfaceHolder = null;
		cancelActiveTouches();
		if (surfaceAttached) {
			surfaceAttached = false;
			UnrealEmbedHost.detachSurface(this, autoTrimOnDetach);
		}
	}

	@Override
	public boolean onTouchEvent(MotionEvent event) {
		if (forwardTouchEvents && surfaceAttached && event != null) {
			final int actionMasked = event.getActionMasked();
			switch (actionMasked) {
				case MotionEvent.ACTION_DOWN:
				case MotionEvent.ACTION_POINTER_DOWN:
					activeTouchPointerIds.add(event.getPointerId(event.getActionIndex()));
					break;
				case MotionEvent.ACTION_UP:
				case MotionEvent.ACTION_POINTER_UP:
					activeTouchPointerIds.remove(event.getPointerId(event.getActionIndex()));
					break;
				case MotionEvent.ACTION_CANCEL:
					activeTouchPointerIds.clear();
					break;
				default:
					break;
			}
			int padLeft = getPaddingLeft();
			int padTop = getPaddingTop();
			int contentW = getWidth() - padLeft - getPaddingRight();
			int contentH = getHeight() - padTop - getPaddingBottom();
			if (contentW <= 0 || contentH <= 0) {
				contentW = getWidth();
				contentH = getHeight();
				padLeft = 0;
				padTop = 0;
			}
			UnrealEmbedHost.dispatchTouchEvent(event, contentW, contentH, padLeft, padTop);
			return true;
		}
		return super.onTouchEvent(event);
	}

	private Activity resolveActivity(Context context) {
		Activity explicit = explicitHostActivity.get();
		if (explicit != null) {
			return explicit;
		}
		Context current = context;
		while (current instanceof ContextWrapper) {
			if (current instanceof Activity) {
				return (Activity) current;
			}
			// Support React Native / Expo ReactContext / ThemedReactContext automatically.
			try {
				java.lang.reflect.Method m = current.getClass().getMethod("getCurrentActivity");
				Object act = m.invoke(current);
				if (act instanceof Activity) {
					return (Activity) act;
				}
			} catch (Exception ignored) {
			}
			current = ((ContextWrapper) current).getBaseContext();
		}
		return null;
	}
}
