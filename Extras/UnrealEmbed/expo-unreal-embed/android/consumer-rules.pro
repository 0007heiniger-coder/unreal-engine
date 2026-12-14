# Copyright Epic Games, Inc. All Rights Reserved.
# Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

# Keep Expo Unreal Embed native bridge and Unreal Engine JNI classes under R8 minification.
-keep class expo.modules.unrealembed.** { *; }
-keep class com.epicgames.unreal.** { *; }
-dontwarn com.epicgames.unreal.**
