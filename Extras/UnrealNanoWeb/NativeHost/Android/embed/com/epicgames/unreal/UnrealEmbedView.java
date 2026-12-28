// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.

package com.epicgames.unreal;

import android.app.Activity;
import android.content.Context;
import android.content.ContextWrapper;
import android.opengl.GLSurfaceView;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.SurfaceView;
import android.view.ViewGroup;
import android.widget.FrameLayout;

import java.lang.ref.WeakReference;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/**
 * Drop-in Android View hosting a Tier 1 Tree-Grown UnrealNano OpenGL ES 3.0 viewport inside any
 * Native Android, Kotlin, Jetpack Compose, Flutter, React Native, or Expo (expo-unreal-embed) hierarchy.
 *
 * API-compatible with Engine/Build/Android/Java/com/epicgames/unreal/UnrealEmbedView.
 */
public class UnrealEmbedView extends FrameLayout {
	private final GLSurfaceView glSurfaceView;
	private WeakReference<Activity> explicitHostActivity = new WeakReference<>(null);
	private String extraCommandLine = "";
	private boolean autoTrimOnDetach = true;
	private boolean forwardTouchEvents = true;
	private boolean hostActivityPaused = false;
	private boolean initialized = false;
	private volatile int sessionGen = 0;

	private float lastTouchX = 0.0f;
	private float lastTouchY = 0.0f;
	private int activePointerId = MotionEvent.INVALID_POINTER_ID;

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

		glSurfaceView = new GLSurfaceView(context);
		glSurfaceView.setEGLContextClientVersion(3);
		glSurfaceView.setEGLConfigChooser(8, 8, 8, 8, 16, 0);
		glSurfaceView.setPreserveEGLContextOnPause(true);
		glSurfaceView.setRenderer(new NanoRenderer(context.getApplicationContext()));
		glSurfaceView.setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);

		FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
			ViewGroup.LayoutParams.MATCH_PARENT,
			ViewGroup.LayoutParams.MATCH_PARENT);
		addView(glSurfaceView, lp);
	}

	public SurfaceView getSurfaceView() {
		return glSurfaceView;
	}

	public GLSurfaceView getGLSurfaceView() {
		return glSurfaceView;
	}

	public void setHostActivity(Activity activity) {
		this.explicitHostActivity = new WeakReference<>(activity);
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
		if (!enabled) {
			activePointerId = MotionEvent.INVALID_POINTER_ID;
		}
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

	void enqueueOnRenderThread(Runnable task) {
		if (task != null) {
			glSurfaceView.queueEvent(task);
		}
	}

	void applyRenderPaused(boolean paused) {
		post(() -> {
			if (paused || hostActivityPaused) {
				glSurfaceView.setRenderMode(GLSurfaceView.RENDERMODE_WHEN_DIRTY);
			} else {
				glSurfaceView.setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);
				glSurfaceView.requestRender();
			}
		});
	}

	void onHostActivityPaused() {
		hostActivityPaused = true;
		glSurfaceView.onPause();
	}

	void onHostActivityResumed() {
		hostActivityPaused = false;
		glSurfaceView.onResume();
		applyRenderPaused(UnrealEmbedHost.isRenderingPaused());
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
		UnrealEmbedHost.registerActiveView(this);
		if (!hostActivityPaused) {
			glSurfaceView.onResume();
		}
	}

	@Override
	protected void onDetachedFromWindow() {
		activePointerId = MotionEvent.INVALID_POINTER_ID;
		if (autoTrimOnDetach && sessionGen > 0) {
			UnrealEmbedHost.trimMemory();
		}
		glSurfaceView.onPause();
		UnrealEmbedHost.unregisterActiveView(this);
		if (viewMessageListener != null) {
			UnrealEmbedHost.removeMessageListener(viewMessageListener);
		}
		if (viewReadyListener != null) {
			UnrealEmbedHost.removeReadyListener(viewReadyListener);
		}
		super.onDetachedFromWindow();
	}

	@Override
	public boolean onTouchEvent(MotionEvent event) {
		if (!forwardTouchEvents || event == null) {
			return super.onTouchEvent(event);
		}
		switch (event.getActionMasked()) {
			case MotionEvent.ACTION_DOWN:
				activePointerId = event.getPointerId(0);
				lastTouchX = event.getX(0);
				lastTouchY = event.getY(0);
				return true;
			case MotionEvent.ACTION_MOVE: {
				int idx = event.findPointerIndex(activePointerId);
				if (idx >= 0) {
					final float dx = event.getX(idx) - lastTouchX;
					final float dy = event.getY(idx) - lastTouchY;
					lastTouchX = event.getX(idx);
					lastTouchY = event.getY(idx);
					glSurfaceView.queueEvent(() -> UnrealEmbedHost.getRuntime().onDrag(dx, dy));
				}
				return true;
			}
			case MotionEvent.ACTION_POINTER_UP: {
				int upIdx = event.getActionIndex();
				if (event.getPointerId(upIdx) == activePointerId) {
					int newIdx = (upIdx == 0) ? 1 : 0;
					if (newIdx < event.getPointerCount()) {
						activePointerId = event.getPointerId(newIdx);
						lastTouchX = event.getX(newIdx);
						lastTouchY = event.getY(newIdx);
					} else {
						activePointerId = MotionEvent.INVALID_POINTER_ID;
					}
				}
				return true;
			}
			case MotionEvent.ACTION_UP:
			case MotionEvent.ACTION_CANCEL:
				activePointerId = MotionEvent.INVALID_POINTER_ID;
				return true;
			default:
				return super.onTouchEvent(event);
		}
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

	private final class NanoRenderer implements GLSurfaceView.Renderer {
		private final Context appContext;
		private long lastNs = 0L;
		private long lastReportNs = 0L;
		private int frameCount = 0;

		NanoRenderer(Context appContext) {
			this.appContext = appContext;
		}

		@Override
		public void onSurfaceCreated(GL10 gl, EGLConfig config) {
			if (initialized || UnrealEmbedHost.hasInitializedNativeBefore()) {
				UnrealEmbedHost.markNativeContextLost();
				UnrealEmbedHost.getRuntime().onContextLost();
				initialized = false;
			}
			lastNs = System.nanoTime();
			lastReportNs = lastNs;
			frameCount = 0;
		}

		@Override
		public void onSurfaceChanged(GL10 gl, int width, int height) {
			if (width <= 0 || height <= 0) {
				return;
			}
			NanoRuntimeAdapter rt = UnrealEmbedHost.getRuntime();
			if (!initialized) {
				int rc = rt.init(appContext, width, height, UnrealEmbedHost::emitMessageToHost);
				if (rc >= 0) {
					sessionGen = rt.getSessionGen();
					initialized = true;
					UnrealEmbedHost.markNativeInitializedAndFlushOnRenderThread();
					UnrealEmbedHost.notifyReady();
				}
			} else {
				rt.resize(width, height);
			}
		}

		@Override
		public void onDrawFrame(GL10 gl) {
			if (!initialized || UnrealEmbedHost.isRenderingPaused()) {
				return;
			}
			long now = System.nanoTime();
			float dt = lastNs > 0L ? Math.min(0.05f, Math.max(0.001f, (now - lastNs) * 1e-9f)) : 0.01667f;
			lastNs = now;
			UnrealEmbedHost.getRuntime().renderFrame(dt);
			frameCount++;
			long elapsedNs = now - lastReportNs;
			if (elapsedNs >= 1_000_000_000L) {
				double ms = (elapsedNs * 1e-6) / Math.max(1, frameCount);
				double fps = ms > 0.0 ? (1000.0 / ms) : 0.0;
				UnrealEmbedHost.updateFrameStats(fps, ms);
				frameCount = 0;
				lastReportNs = now;
			}
		}
	}
}
