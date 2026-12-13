// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

const fs = require('fs');
const path = require('path');

function loadConfigPlugins() {
  try {
    return require('@expo/config-plugins');
  } catch {
    const resolved = require.resolve('@expo/config-plugins', {
      paths: [process.cwd(), __dirname],
    });
    return require(resolved);
  }
}

const {
  withAppBuildGradle,
  withGradleProperties,
  withXcodeProject,
  withDangerousMod,
} = loadConfigPlugins();

/**
 * Expo Config Plugin wiring Unreal-as-a-Library (.aar on Android, .xcframework + .podspec on iOS)
 * into an Expo managed / prebuild project.
 *
 * Example app.json:
 *   "plugins": [
 *     ["expo-unreal-embed", {
 *       "androidAarPath": "./unreal/LowSpecBench-Android-Shipping-arm64.aar",
 *       "iosXcframeworkPath": "./unreal/UnrealEngine.xcframework",
 *       "iosPodspecPath": "./unreal/UnrealEngine.podspec"
 *     }]
 *   ]
 */
function withUnrealEngine(config, props = {}) {
  const {
    androidAarPath,
    androidDependenciesPath,
    androidMinSdkVersion = 28,
    iosXcframeworkPath,
    iosPodspecPath,
    iosFrameworkName = 'UnrealEngine',
    iosDeploymentTarget = '17.0',
  } = props;

  // 1. Copy Android AAR + dependencies sidecar into android/app/libs/ during prebuild
  if (androidAarPath) {
    config = withDangerousMod(config, [
      'android',
      async (modConfig) => {
        const projectRoot = modConfig.modRequest.projectRoot;
        const androidRoot = modConfig.modRequest.platformProjectRoot;
        const srcAar = path.resolve(projectRoot, androidAarPath);
        if (!fs.existsSync(srcAar)) {
          throw new Error(`[expo-unreal-embed] Android AAR not found at: ${srcAar}`);
        }
        const libsDir = path.join(androidRoot, 'app', 'libs');
        fs.mkdirSync(libsDir, { recursive: true });
        const destAar = path.join(libsDir, 'unrealLibrary.aar');
        fs.copyFileSync(srcAar, destAar);

        const inferredDeps = androidDependenciesPath
          ? path.resolve(projectRoot, androidDependenciesPath)
          : srcAar.replace(/\.aar$/i, '.dependencies.gradle');
        if (fs.existsSync(inferredDeps)) {
          fs.copyFileSync(inferredDeps, path.join(libsDir, 'unrealLibrary.dependencies.gradle'));
        }
        return modConfig;
      },
    ]);

    config = withGradleProperties(config, (modConfig) => {
      const updates = [
        { key: 'unrealEmbed.aarPath', value: 'app/libs/unrealLibrary.aar' },
        { key: 'android.minSdkVersion', value: String(androidMinSdkVersion) },
      ];
      for (const { key, value } of updates) {
        modConfig.modResults = modConfig.modResults.filter((item) => item.key !== key);
        modConfig.modResults.push({ type: 'property', key, value });
      }
      return modConfig;
    });

    config = withAppBuildGradle(config, (modConfig) => {
      let contents = modConfig.modResults.contents;
      const marker = '// [expo-unreal-embed]';
      if (!contents.includes(marker)) {
        const unrealBlock = `
${marker}
android {
    compileOptions {
        coreLibraryDesugaringEnabled true
    }
    androidResources {
        noCompress += ["obb", "png", "pak", "ucas", "utoc"]
    }
    packagingOptions {
        jniLibs {
            useLegacyPackaging = true
        }
    }
}

dependencies {
    implementation files("libs/unrealLibrary.aar")
    coreLibraryDesugaring "com.android.tools:desugar_jdk_libs:2.1.5"
    implementation "androidx.appcompat:appcompat:1.6.1"
    implementation "androidx.lifecycle:lifecycle-extensions:2.2.0"
    implementation "androidx.webkit:webkit:1.14.0"
    implementation "com.google.android.gms:play-services-auth:20.7.0"
    implementation "com.google.android.gms:play-services-games-v2:19.0.0"
}
`;
        contents = `${contents}\n${unrealBlock}`;
        modConfig.modResults.contents = contents;
      }
      return modConfig;
    });
  }

  // 2. Wire iOS XCFramework + CocoaPod into ios/UnrealEngine/ and Podfile during prebuild
  if (iosXcframeworkPath) {
    config = withXcodeProject(config, (modConfig) => {
      const xcodeProject = modConfig.modResults;
      const configurations = xcodeProject.pbxXCBuildConfigurationSection();
      for (const key of Object.keys(configurations)) {
        const entry = configurations[key];
        if (entry && typeof entry === 'object' && entry.buildSettings && entry.buildSettings.IPHONEOS_DEPLOYMENT_TARGET) {
          entry.buildSettings.IPHONEOS_DEPLOYMENT_TARGET = String(iosDeploymentTarget);
        }
      }
      return modConfig;
    });

    config = withDangerousMod(config, [
      'ios',
      async (modConfig) => {
        const projectRoot = modConfig.modRequest.projectRoot;
        const iosRoot = modConfig.modRequest.platformProjectRoot;
        const srcXcf = path.resolve(projectRoot, iosXcframeworkPath);
        if (fs.existsSync(srcXcf)) {
          const destDir = path.join(iosRoot, 'UnrealEngine');
          fs.mkdirSync(destDir, { recursive: true });
          const destXcf = path.join(destDir, `${iosFrameworkName}.xcframework`);
          fs.rmSync(destXcf, { recursive: true, force: true });
          fs.cpSync(srcXcf, destXcf, { recursive: true });

          const srcPodspec = iosPodspecPath
            ? path.resolve(projectRoot, iosPodspecPath)
            : path.join(path.dirname(srcXcf), `${iosFrameworkName}.podspec`);
          if (fs.existsSync(srcPodspec)) {
            fs.copyFileSync(srcPodspec, path.join(destDir, `${iosFrameworkName}.podspec`));
          }

          const podfilePropsPath = path.join(iosRoot, 'Podfile.properties.json');
          if (fs.existsSync(podfilePropsPath)) {
            const podfileProps = JSON.parse(fs.readFileSync(podfilePropsPath, 'utf8'));
            podfileProps['ios.deploymentTarget'] = String(iosDeploymentTarget);
            fs.writeFileSync(podfilePropsPath, JSON.stringify(podfileProps, null, 2) + '\n');
          }

          const podfilePath = path.join(iosRoot, 'Podfile');
          if (fs.existsSync(podfilePath)) {
            let podfile = fs.readFileSync(podfilePath, 'utf8');
            const podLine = `  pod '${iosFrameworkName}', :path => './UnrealEngine'`;
            if (!podfile.includes(podLine)) {
              podfile = podfile.replace(
                /use_expo_modules!/,
                `use_expo_modules!\n${podLine}`
              );
              fs.writeFileSync(podfilePath, podfile);
            }
          }
        }
        return modConfig;
      },
    ]);
  }

  return config;
}

module.exports = withUnrealEngine;
