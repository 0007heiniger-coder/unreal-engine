// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

package com.epicgames.unreal;

import android.app.Activity;
import android.app.Dialog;
import android.app.AlertDialog;
import android.content.DialogInterface;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.concurrent.CountDownLatch;
import android.view.View;
import android.view.Gravity;

/*
	Utility class to manage displaying a message box
	with any number of buttons.
*/
class MessageBox01
	implements View.OnClickListener
{
	public MessageBox01()
	{
	}
	
	public void setCaption(String text)
	{
		Caption = text;
	}
	
	public void setText(String text)
	{
		Text = text;
	}
	
	public void addButton(String text)
	{
		ButtonText.add(text);
	}
	
	public void clear()
	{
		Caption = "";
		Text = "";
		ButtonText.clear();
		ButtonPressed = -1;
	}
	
	public int show()
	{
		ButtonPressed = -1;
		createAlert();
		final AlertDialog dialog = Alert;
		if (null != dialog && GameActivity.isValidGameActivity())
		{
			GameActivity.Get().postToUiThread(new Runnable()
				{
					public void run()
					{
						try
						{
							dialog.show();
						}
						catch (Throwable t)
						{
							GameActivity.Log.error("MessageBox01: failed to show AlertDialog for Caption=" + Caption + ", text=" + Text + ": " + t);
							dismissAlert();
						}
					}
				});
			while (ButtonPressed == -1 && Alert != null)
			{
				try
				{
					java.lang.Thread.sleep(100);
				}
				catch (java.lang.InterruptedException e)
				{
					Thread.currentThread().interrupt();
					break;
				}
			}
		}
		return ButtonPressed;
	}
	
	protected void createAlert()
	{
		dismissAlert();

		if (GameActivity.isStandaloneMode() || GameActivity.isEmbeddedMode())
		{
			GameActivity.Log.warn("AlertBox messages are suppressed in Standalone/Embedded mode! Caption=" + Caption + ", text=" + Text);
			return;
		}

		if (GameApplication.getAppContext() == null)
		{
			GameActivity.Log.error("GameApplication.getAppContext() is NULL and cannot create Alert for Caption=" + Caption + ", text=" + Text);
			return;
		}
		if (!GameActivity.isValidGameActivity() || GameActivity.Get().getApplicationContext() == null || GameActivity.getCurrentActivityContext() == null)
		{
			GameActivity.Log.error("GameActivity Application Context is not VALID yet! Cannot create Alert for Caption=" + Caption + ", text=" + Text);
			return;
		}

		final Activity hostActivity = GameActivity.Get().getHostActivity();
		if (hostActivity == null || hostActivity.isFinishing() || hostActivity.isDestroyed())
		{
			GameActivity.Log.error("GameActivity host Activity is not ready for AlertDialog! Caption=" + Caption + ", text=" + Text);
			return;
		}
		
		ButtonIdToIndex.clear();
		Builder = new AlertDialog.Builder(hostActivity);
		Builder.setTitle(Caption);
		Builder.setMessage(Text);
		if (ButtonText.size() >= 1)
		{
			Builder.setPositiveButton(ButtonText.get(0), null);
		}
		if (ButtonText.size() >= 2)
		{
			Builder.setNeutralButton(ButtonText.get(1), null);
		}
		Alert = null;
		final AlertDialog.Builder pendingBuilder = Builder;
		final CountDownLatch createLatch = new CountDownLatch(1);
		GameActivity.Get().postToUiThread(new Runnable()
			{
				public void run()
				{
					try
					{
						Alert = pendingBuilder.create();
					}
					catch (Throwable t)
					{
						GameActivity.Log.error("MessageBox01: failed to create AlertDialog for Caption=" + Caption + ", text=" + Text + ": " + t);
						Alert = null;
					}
					finally
					{
						createLatch.countDown();
					}
				}
			});
		try
		{
			createLatch.await();
		}
		catch (java.lang.InterruptedException e)
		{
			Thread.currentThread().interrupt();
		}
		Builder = null;
		if (null == Alert)
		{
			return;
		}
		Alert.setCancelable(false);
		Alert.setCanceledOnTouchOutside(false);
		Alert.setOnShowListener(new DialogInterface.OnShowListener() {
			public void onShow(DialogInterface dialog)
			{
				android.widget.Button button = null;
				if (ButtonText.size() >= 1)
				{
					button = Alert.getButton(
						android.content.DialogInterface.BUTTON_POSITIVE);
					registerButton(button, 0);
				}
				if (ButtonText.size() >= 2)
				{
					button = Alert.getButton(
						android.content.DialogInterface.BUTTON_NEUTRAL);
					registerButton(button, 1);
				}
				if (button != null)
				{
					android.view.ViewGroup parent = (android.view.ViewGroup)button.getParent();
					for (int i = 2; i < ButtonText.size(); ++i)
					{
						button = new android.widget.Button(hostActivity);
						button.setText(ButtonText.get(i));
						parent.addView(button);
						registerButton(button, i);
					}
				}
			}
			});
	}
	
	protected void registerButton(android.widget.Button button, int button_index)
	{
		if (button == null)
		{
			return;
		}
		int new_id = button.getId();
		if (new_id == View.NO_ID)
		{
			new_id = View.generateViewId();
		}
		button.setId(new_id);
		ButtonIdToIndex.put(new_id, button_index);
		button.setOnClickListener(this);
		if (ButtonText.size() > 1)
		{
			android.widget.LinearLayout.LayoutParams params
				= (android.widget.LinearLayout.LayoutParams) button.getLayoutParams();
			params.gravity = Gravity.FILL;
			params.weight = 1.0f;
			params.width = android.widget.LinearLayout.LayoutParams.FILL_PARENT;
			button.setLayoutParams(params);
		}
	}
	
	public void onClick(android.view.View button)
	{
		Integer idx = ButtonIdToIndex.get(button.getId());
		ButtonPressed = (idx != null) ? idx : 0;
		dismissAlert();
	}
	
	protected void dismissAlert()
	{
		AlertDialog dialog = Alert;
		Alert = null;
		if (null != dialog)
		{
			try
			{
				dialog.dismiss();
			}
			catch (Throwable ignored)
			{
			}
		}
	}
	
	protected String Caption = "";
	protected String Text = "";
	protected ArrayList<String> ButtonText
		= new ArrayList<String>();
	protected volatile int ButtonPressed = -1;
	protected volatile AlertDialog Alert = null;
	protected HashMap<Integer,Integer> ButtonIdToIndex = new HashMap<Integer,Integer>();
	protected AlertDialog.Builder Builder = null;
}
