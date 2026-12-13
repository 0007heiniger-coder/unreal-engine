// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

package com.epicgames.unreal;

import android.app.Activity;
import android.content.Context;
import android.content.ContextWrapper;
import android.graphics.PixelFormat;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.ViewGroup;
import android.widget.FrameLayout;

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
		}
	}

	public void setExtraCommandLine(String cmdLine) {
		this.extraCommandLine = (cmdLine != null) ? cmdLine : "";
	}

	public void setAutoTrimOnDetach(boolean enabled) {
		this.autoTrimOnDetach = enabled;
	}

	public void setForwardTouchEvents(boolean enabled) {
		this.forwardTouchEvents = enabled;
	}

	public void setMessageListener(UnrealEmbedHost.MessageListener listener) {
		if (viewMessageListener != null) {
			UnrealEmbedHost.removeMessageListener(viewMessageListener);
		}
		viewMessageListener = listener;
		if (viewMessageListener != null) {
			UnrealEmbedHost.addMessageListener(viewMessageListener);
		}
	}

	public void setReadyListener(UnrealEmbedHost.ReadyListener listener) {
		if (viewReadyListener != null) {
			UnrealEmbedHost.removeReadyListener(viewReadyListener);
		}
		viewReadyListener = listener;
		if (viewReadyListener != null) {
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
	}

	@Override
	protected void onDetachedFromWindow() {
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

	@Override
	public void surfaceCreated(SurfaceHolder holder) {
		Activity hostActivity = resolveActivity(getContext());
		if (hostActivity != null) {
			UnrealEmbedHost.ensureStarted(hostActivity, extraCommandLine);
		}
		int w = Math.max(1, surfaceView.getWidth() > 0 ? surfaceView.getWidth() : getWidth());
		int h = Math.max(1, surfaceView.getHeight() > 0 ? surfaceView.getHeight() : getHeight());
		surfaceAttached = true;
		UnrealEmbedHost.attachSurface(this, holder.getSurface(), w, h);
	}

	@Override
	public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
		if (width > 0 && height > 0) {
			if (!surfaceAttached) {
				surfaceAttached = true;
				UnrealEmbedHost.attachSurface(this, holder.getSurface(), width, height);
			} else {
				UnrealEmbedHost.resizeSurface(this, width, height);
			}
		}
	}

	@Override
	public void surfaceDestroyed(SurfaceHolder holder) {
		if (surfaceAttached) {
			surfaceAttached = false;
			UnrealEmbedHost.detachSurface(this, autoTrimOnDetach);
		}
	}

	@Override
	public boolean onTouchEvent(MotionEvent event) {
		if (forwardTouchEvents && surfaceAttached) {
			UnrealEmbedHost.dispatchTouchEvent(event, getWidth(), getHeight());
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
