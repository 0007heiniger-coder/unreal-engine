// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

const fs = require('fs');
const path = require('path');

const FRAMEWORK_NAME_REGEX = /^[A-Za-z_][A-Za-z0-9_]*$/;
const SUPPORTED_IOS_FRAMEWORK_NAME = 'UnrealEngine';

const GRADLE_START_MARKER = '// [expo-unreal-embed:start]';
const GRADLE_END_MARKER = '// [expo-unreal-embed:end]';
const GRADLE_LEGACY_MARKER = '// [expo-unreal-embed]';

const PODFILE_START_MARKER = '# [expo-unreal-embed:start]';
const PODFILE_END_MARKER = '# [expo-unreal-embed:end]';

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
  withPodfile,
  withPodfileProperties,
  withDangerousMod,
} = loadConfigPlugins();

function validateIosFrameworkName(frameworkName) {
  if (typeof frameworkName !== 'string' || !FRAMEWORK_NAME_REGEX.test(frameworkName)) {
    throw new Error(
      `[expo-unreal-embed] Invalid iosFrameworkName "${String(frameworkName)}". ` +
        `Expected a valid Apple/Swift module identifier matching ${FRAMEWORK_NAME_REGEX}.`
    );
  }
  if (frameworkName !== SUPPORTED_IOS_FRAMEWORK_NAME) {
    throw new Error(
      `[expo-unreal-embed] Unsupported iosFrameworkName "${frameworkName}". ` +
        `ExpoUnrealEmbed links Swift directly via "import ${SUPPORTED_IOS_FRAMEWORK_NAME}", ` +
        `so iosFrameworkName must be "${SUPPORTED_IOS_FRAMEWORK_NAME}".`
    );
  }
}

function resolveCanonicalPath(targetPath) {
  const abs = path.resolve(targetPath);
  if (fs.existsSync(abs)) {
    return fs.realpathSync(abs);
  }
  const trailingSegments = [];
  let cursor = abs;
  while (!fs.existsSync(cursor)) {
    const parent = path.dirname(cursor);
    if (parent === cursor) {
      break;
    }
    trailingSegments.unshift(path.basename(cursor));
    cursor = parent;
  }
  const canonicalBase = fs.existsSync(cursor) ? fs.realpathSync(cursor) : cursor;
  return path.join(canonicalBase, ...trailingSegments);
}

function isSameOrNestedPath(pathA, pathB) {
  const relAB = path.relative(pathA, pathB);
  const relBA = path.relative(pathB, pathA);
  const aContainsB = relAB === '' || (!relAB.startsWith('..') && !path.isAbsolute(relAB));
  const bContainsA = relBA === '' || (!relBA.startsWith('..') && !path.isAbsolute(relBA));
  return aContainsB || bContainsA;
}

function isStrictChildPath(childPath, parentDir) {
  const rel = path.relative(parentDir, childPath);
  return rel !== '' && !rel.startsWith('..') && !path.isAbsolute(rel);
}

function compareVersions(versionA, versionB) {
  const cleanA = String(versionA).trim().replace(/^['"]|['"]$/g, '');
  const cleanB = String(versionB).trim().replace(/^['"]|['"]$/g, '');
  const partsA = cleanA.split('.').map((part) => parseInt(part, 10) || 0);
  const partsB = cleanB.split('.').map((part) => parseInt(part, 10) || 0);
  const len = Math.max(partsA.length, partsB.length);
  for (let i = 0; i < len; i++) {
    const a = partsA[i] || 0;
    const b = partsB[i] || 0;
    if (a !== b) {
      return a > b ? 1 : -1;
    }
  }
  return 0;
}

function maxVersion(existing, required) {
  if (existing == null || String(existing).trim() === '') {
    return String(required);
  }
  return compareVersions(existing, required) >= 0 ? String(existing).trim() : String(required);
}

function escapeRegExp(str) {
  return str.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

function stripManagedGradleBlock(contents) {
  const delimitedRegex = new RegExp(
    `\\n*${escapeRegExp(GRADLE_START_MARKER)}[\\s\\S]*?${escapeRegExp(GRADLE_END_MARKER)}\\n*`,
    'm'
  );
  if (delimitedRegex.test(contents)) {
    return contents.replace(delimitedRegex, '\n');
  }

  const legacyIdx = contents.indexOf(GRADLE_LEGACY_MARKER);
  if (legacyIdx !== -1) {
    return contents.slice(0, legacyIdx);
  }

  return contents;
}

function replaceManagedGradleBlock(contents, block) {
  const delimitedRegex = new RegExp(
    `${escapeRegExp(GRADLE_START_MARKER)}[\\s\\S]*?${escapeRegExp(GRADLE_END_MARKER)}`,
    'm'
  );
  if (delimitedRegex.test(contents)) {
    return contents.replace(delimitedRegex, block);
  }

  // Cleanly upgrade an older un-delimited block injected by a previous prebuild
  const legacyIdx = contents.indexOf(GRADLE_LEGACY_MARKER);
  if (legacyIdx !== -1) {
    const prefix = contents.slice(0, legacyIdx).replace(/\s+$/, '');
    return `${prefix}\n\n${block}\n`;
  }

  return `${contents.replace(/\s+$/, '')}\n\n${block}\n`;
}

function buildGroovyGradleBlock(existingContents = '') {
  const hostContents = stripManagedGradleBlock(existingContents);
  const hasDesugaringFlag = /coreLibraryDesugaringEnabled\s+true/.test(hostContents);
  const hasDesugaringDep = /coreLibraryDesugaring\s+['"]com\.android\.tools:desugar_jdk_libs:/.test(hostContents);

  const compileOptionsBlock = hasDesugaringFlag
    ? ''
    : `    compileOptions {\n        coreLibraryDesugaringEnabled true\n    }\n`;
  const desugaringDepLine = hasDesugaringDep
    ? ''
    : `    coreLibraryDesugaring 'com.android.tools:desugar_jdk_libs:2.1.5'\n`;

  return `${GRADLE_START_MARKER}
android {
${compileOptionsBlock}    androidResources {
        // Keep Unreal cooked asset containers (including main.obb.png) uncompressed for direct AAssetManager access.
        noCompress += ["obb", "obb.png", "pak", "ucas", "utoc"]
    }
    packaging {
        jniLibs {
            useLegacyPackaging = true
        }
    }
}

dependencies {
    implementation files("libs/unrealLibrary.aar")
${desugaringDepLine}    if (!file("libs/unrealLibrary.dependencies.gradle").exists()) {
        // Minimal fallback when no UE-generated .dependencies.gradle sidecar is present.
        implementation "androidx.appcompat:appcompat:1.6.1"
    }
}

if (file("libs/unrealLibrary.dependencies.gradle").exists()) {
    apply from: "libs/unrealLibrary.dependencies.gradle"
}
${GRADLE_END_MARKER}`;
}

function buildKotlinGradleBlock(existingContents = '') {
  const hostContents = stripManagedGradleBlock(existingContents);
  const hasDesugaringFlag = /isCoreLibraryDesugaringEnabled\s*=\s*true/.test(hostContents);
  const hasDesugaringDep = /coreLibraryDesugaring\s*\(\s*["']com\.android\.tools:desugar_jdk_libs:/.test(hostContents);

  const compileOptionsBlock = hasDesugaringFlag
    ? ''
    : `    compileOptions {\n        isCoreLibraryDesugaringEnabled = true\n    }\n`;
  const desugaringDepLine = hasDesugaringDep
    ? ''
    : `    coreLibraryDesugaring("com.android.tools:desugar_jdk_libs:2.1.5")\n`;

  return `${GRADLE_START_MARKER}
android {
${compileOptionsBlock}    androidResources {
        // Keep Unreal cooked asset containers (including main.obb.png) uncompressed for direct AAssetManager access.
        noCompress += listOf("obb", "obb.png", "pak", "ucas", "utoc")
    }
    packaging {
        jniLibs {
            useLegacyPackaging = true
        }
    }
}

dependencies {
    implementation(files("libs/unrealLibrary.aar"))
${desugaringDepLine}    if (!file("libs/unrealLibrary.dependencies.gradle").exists()) {
        // Minimal fallback when no UE-generated .dependencies.gradle sidecar is present.
        implementation("androidx.appcompat:appcompat:1.6.1")
    }
}

if (file("libs/unrealLibrary.dependencies.gradle").exists()) {
    apply(from = "libs/unrealLibrary.dependencies.gradle")
}
${GRADLE_END_MARKER}`;
}

function removeManagedPodfileBlock(podfile) {
  const delimitedRegex = new RegExp(
    `^[ \\t]*${escapeRegExp(PODFILE_START_MARKER)}[\\s\\S]*?${escapeRegExp(PODFILE_END_MARKER)}[ \\t]*\\r?\\n?`,
    'm'
  );
  return podfile.replace(delimitedRegex, '');
}

function getMainApplicationConfigurationUuids(xcodeProject) {
  const nativeTargets = (xcodeProject.pbxNativeTargetSection && xcodeProject.pbxNativeTargetSection()) || {};
  const configLists = (xcodeProject.pbxXCConfigurationList && xcodeProject.pbxXCConfigurationList()) || {};
  const configUuids = new Set();

  for (const key of Object.keys(nativeTargets)) {
    if (key.endsWith('_comment')) {
      continue;
    }
    const target = nativeTargets[key];
    if (!target || typeof target !== 'object') {
      continue;
    }
    const productType = String(target.productType || '').replace(/^"|"$/g, '');
    if (productType !== 'com.apple.product-type.application') {
      continue;
    }
    const list = configLists[target.buildConfigurationList];
    if (list && Array.isArray(list.buildConfigurations)) {
      for (const cfg of list.buildConfigurations) {
        if (cfg && cfg.value) {
          configUuids.add(cfg.value);
        }
      }
    }
  }

  if (configUuids.size === 0 && typeof xcodeProject.getFirstTarget === 'function') {
    const firstTarget = xcodeProject.getFirstTarget();
    const listId = firstTarget && firstTarget.firstTarget && firstTarget.firstTarget.buildConfigurationList;
    const list = listId && configLists[listId];
    if (list && Array.isArray(list.buildConfigurations)) {
      for (const cfg of list.buildConfigurations) {
        if (cfg && cfg.value) {
          configUuids.add(cfg.value);
        }
      }
    }
  }

  return configUuids;
}

function updatePodfileContents(podfile, iosFrameworkName) {
  const buildBlock = (indent) =>
    `${indent}${PODFILE_START_MARKER}\n` +
    `${indent}pod '${iosFrameworkName}', :path => './UnrealEngine'\n` +
    `${indent}${PODFILE_END_MARKER}`;

  const delimitedRegex = new RegExp(
    `^([ \\t]*)${escapeRegExp(PODFILE_START_MARKER)}[\\s\\S]*?${escapeRegExp(PODFILE_END_MARKER)}[ \\t]*$`,
    'm'
  );
  if (delimitedRegex.test(podfile)) {
    return podfile.replace(delimitedRegex, (_match, indent) => buildBlock(indent));
  }

  // Strip legacy un-delimited pod line if upgrading an existing Podfile without --clean
  const legacyPodLineRegex = new RegExp(
    `^[ \\t]*pod\\s+['"]${escapeRegExp(iosFrameworkName)}['"],\\s*:path\\s*=>\\s*['"]\\.\\/UnrealEngine['"][ \\t]*\\r?\\n?`,
    'gm'
  );
  const cleaned = podfile.replace(legacyPodLineRegex, '');

  const anchorRegex = /^([ \t]*)(use_expo_modules!.*)$/m;
  const match = cleaned.match(anchorRegex);
  if (!match) {
    throw new Error(
      '[expo-unreal-embed] Could not find "use_expo_modules!" in ios/Podfile to inject the UnrealEngine CocoaPod.'
    );
  }

  const indent = match[1];
  return cleaned.replace(anchorRegex, (_full, lineIndent, anchorCall) => {
    return `${lineIndent}${anchorCall}\n${buildBlock(indent)}`;
  });
}

function validateAndResolveIosArtifacts(
  projectRoot,
  iosRoot,
  { iosXcframeworkPath, iosPodspecPath, iosFrameworkName, allowMissingArtifacts = false }
) {
  const srcXcf = path.resolve(projectRoot, iosXcframeworkPath);
  if (!fs.existsSync(srcXcf) || !fs.statSync(srcXcf).isDirectory()) {
    if (allowMissingArtifacts) {
      return { missing: true, missingReason: `iOS XCFramework not found at: ${srcXcf}` };
    }
    throw new Error(
      `[expo-unreal-embed] iOS XCFramework not found at: ${srcXcf}. ` +
        `Build it with \`npm run build-unreal-ios\` (or set ALLOW_MISSING_UNREAL_ARTIFACTS=1 to skip during prebuild).`
    );
  }

  const srcPodspec = iosPodspecPath
    ? path.resolve(projectRoot, iosPodspecPath)
    : path.join(path.dirname(srcXcf), `${iosFrameworkName}.podspec`);
  if (!fs.existsSync(srcPodspec) || !fs.statSync(srcPodspec).isFile()) {
    if (allowMissingArtifacts) {
      return { missing: true, missingReason: `iOS podspec not found at: ${srcPodspec}` };
    }
    throw new Error(
      `[expo-unreal-embed] iOS podspec not found at: ${srcPodspec}. ` +
        `Build it with \`npm run build-unreal-ios\` (or set ALLOW_MISSING_UNREAL_ARTIFACTS=1 to skip during prebuild).`
    );
  }

  const destDir = path.join(iosRoot, 'UnrealEngine');
  const destXcf = path.join(destDir, `${iosFrameworkName}.xcframework`);
  const destPodspec = path.join(destDir, `${iosFrameworkName}.podspec`);

  const canonDestDir = resolveCanonicalPath(destDir);
  const canonSrcXcf = resolveCanonicalPath(srcXcf);
  const canonDestXcf = resolveCanonicalPath(destXcf);
  const canonSrcPodspec = resolveCanonicalPath(srcPodspec);
  const canonDestPodspec = resolveCanonicalPath(destPodspec);

  if (!isStrictChildPath(canonDestXcf, canonDestDir) || !isStrictChildPath(canonDestPodspec, canonDestDir)) {
    throw new Error(
      `[expo-unreal-embed] Resolved iOS destination escaped managed directory "${canonDestDir}".`
    );
  }

  if (isSameOrNestedPath(canonSrcXcf, canonDestXcf) || isSameOrNestedPath(canonSrcXcf, canonDestDir)) {
    throw new Error(
      `[expo-unreal-embed] iosXcframeworkPath (${canonSrcXcf}) must not point to or overlap ` +
        `the managed prebuild directory (${canonDestDir}). Store the source XCFramework outside ios/UnrealEngine/.`
    );
  }

  if (canonSrcPodspec !== canonDestPodspec && isSameOrNestedPath(canonSrcPodspec, canonDestPodspec)) {
    throw new Error(
      `[expo-unreal-embed] iosPodspecPath (${canonSrcPodspec}) must not overlap destination (${canonDestPodspec}).`
    );
  }

  return {
    srcXcf,
    srcPodspec,
    destDir,
    destXcf,
    destPodspec,
    samePodspec: canonSrcPodspec === canonDestPodspec,
  };
}

function copyDirectoryAtomically(srcDir, destDir, baseName) {
  const parentDir = path.dirname(destDir);
  const stamp = `${process.pid}-${Date.now()}`;
  const tmpDir = path.join(parentDir, `.${baseName}.tmp-${stamp}`);
  const backupDir = path.join(parentDir, `.${baseName}.bak-${stamp}`);

  try {
    fs.rmSync(tmpDir, { recursive: true, force: true });
    fs.cpSync(srcDir, tmpDir, { recursive: true });

    if (fs.existsSync(destDir)) {
      fs.rmSync(backupDir, { recursive: true, force: true });
      fs.renameSync(destDir, backupDir);
    }

    fs.renameSync(tmpDir, destDir);

    if (fs.existsSync(backupDir)) {
      fs.rmSync(backupDir, { recursive: true, force: true });
    }
  } catch (err) {
    if (!fs.existsSync(destDir) && fs.existsSync(backupDir)) {
      try {
        fs.renameSync(backupDir, destDir);
      } catch {
        // Ignore rollback failure and rethrow original error
      }
    }
    try {
      fs.rmSync(tmpDir, { recursive: true, force: true });
    } catch {
      // Ignore temp cleanup failure
    }
    throw err;
  }
}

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
    iosFrameworkName = SUPPORTED_IOS_FRAMEWORK_NAME,
    iosDeploymentTarget = '17.0',
    allowMissingArtifacts = false,
  } = props;

  const isAllowMissing = () =>
    Boolean(allowMissingArtifacts) || process.env.ALLOW_MISSING_UNREAL_ARTIFACTS === '1';

  if (iosXcframeworkPath || props.iosFrameworkName !== undefined) {
    validateIosFrameworkName(iosFrameworkName);
  }

  // 1. Copy Android AAR + dependencies sidecar into android/app/libs/ during prebuild
  if (androidAarPath) {
    const parsedMinSdk = Number.parseInt(String(androidMinSdkVersion), 10);
    if (!Number.isFinite(parsedMinSdk) || parsedMinSdk <= 0) {
      throw new Error(`[expo-unreal-embed] Invalid androidMinSdkVersion: ${String(androidMinSdkVersion)}`);
    }

    config = withDangerousMod(config, [
      'android',
      async (modConfig) => {
        const projectRoot = modConfig.modRequest.projectRoot;
        const androidRoot = modConfig.modRequest.platformProjectRoot;
        const srcAar = path.resolve(projectRoot, androidAarPath);
        if (!fs.existsSync(srcAar)) {
          if (isAllowMissing()) {
            console.warn(
              `[expo-unreal-embed] Android AAR not found at ${srcAar}; skipping copy because allowMissingArtifacts is enabled.`
            );
            return modConfig;
          }
          throw new Error(
            `[expo-unreal-embed] Android AAR not found at: ${srcAar}. ` +
              `Build it with \`npm run build-unreal-android\` (or set ALLOW_MISSING_UNREAL_ARTIFACTS=1 to skip during prebuild).`
          );
        }

        const libsDir = path.join(androidRoot, 'app', 'libs');
        fs.mkdirSync(libsDir, { recursive: true });
        const destAar = path.join(libsDir, 'unrealLibrary.aar');
        if (resolveCanonicalPath(srcAar) !== resolveCanonicalPath(destAar)) {
          fs.copyFileSync(srcAar, destAar);
        }

        const destDeps = path.join(libsDir, 'unrealLibrary.dependencies.gradle');
        if (androidDependenciesPath) {
          const explicitDeps = path.resolve(projectRoot, androidDependenciesPath);
          if (!fs.existsSync(explicitDeps)) {
            throw new Error(`[expo-unreal-embed] Android dependencies sidecar not found at: ${explicitDeps}`);
          }
          if (resolveCanonicalPath(explicitDeps) !== resolveCanonicalPath(destDeps)) {
            fs.copyFileSync(explicitDeps, destDeps);
          }
        } else {
          const inferredDeps = srcAar.replace(/\.aar$/i, '.dependencies.gradle');
          if (fs.existsSync(inferredDeps)) {
            if (resolveCanonicalPath(inferredDeps) !== resolveCanonicalPath(destDeps)) {
              fs.copyFileSync(inferredDeps, destDeps);
            }
          } else if (fs.existsSync(destDeps)) {
            // Remove stale sidecar copied from an earlier AAR build
            fs.rmSync(destDeps, { force: true });
          }
        }

        return modConfig;
      },
    ]);

    config = withGradleProperties(config, (modConfig) => {
      const existingMinSdkProp = modConfig.modResults.find(
        (item) => item.type === 'property' && item.key === 'android.minSdkVersion'
      );
      const existingMinSdk = existingMinSdkProp ? Number.parseInt(String(existingMinSdkProp.value), 10) : NaN;
      const effectiveMinSdk = Number.isFinite(existingMinSdk)
        ? Math.max(existingMinSdk, parsedMinSdk)
        : parsedMinSdk;

      const updates = [
        { key: 'unrealEmbed.aarPath', value: 'app/libs/unrealLibrary.aar' },
        { key: 'android.minSdkVersion', value: String(effectiveMinSdk) },
      ];
      for (const { key, value } of updates) {
        modConfig.modResults = modConfig.modResults.filter((item) => item.key !== key);
        modConfig.modResults.push({ type: 'property', key, value });
      }
      return modConfig;
    });

    config = withAppBuildGradle(config, (modConfig) => {
      const srcAar = path.resolve(modConfig.modRequest.projectRoot, androidAarPath);
      if (!fs.existsSync(srcAar) && isAllowMissing()) {
        modConfig.modResults.contents = stripManagedGradleBlock(modConfig.modResults.contents);
        return modConfig;
      }
      const isKotlinDsl = modConfig.modResults.language === 'kt';
      const unrealBlock = isKotlinDsl
        ? buildKotlinGradleBlock(modConfig.modResults.contents)
        : buildGroovyGradleBlock(modConfig.modResults.contents);
      modConfig.modResults.contents = replaceManagedGradleBlock(modConfig.modResults.contents, unrealBlock);
      return modConfig;
    });
  }

  // 2. Wire iOS XCFramework + CocoaPod into ios/UnrealEngine/ and Podfile during prebuild
  if (iosXcframeworkPath) {
    config = withXcodeProject(config, (modConfig) => {
      const resolved = validateAndResolveIosArtifacts(
        modConfig.modRequest.projectRoot,
        modConfig.modRequest.platformProjectRoot,
        {
          iosXcframeworkPath,
          iosPodspecPath,
          iosFrameworkName,
          allowMissingArtifacts: isAllowMissing(),
        }
      );
      if (resolved.missing) {
        console.warn(
          `[expo-unreal-embed] ${resolved.missingReason}; skipping XCFramework check because allowMissingArtifacts is enabled.`
        );
      }

      // Only bump IPHONEOS_DEPLOYMENT_TARGET on the main iOS application target(s)
      // so App Clip, WidgetKit, Notification Service, and test targets stay untouched.
      const xcodeProject = modConfig.modResults;
      const configurations = xcodeProject.pbxXCBuildConfigurationSection();
      const appConfigUuids = getMainApplicationConfigurationUuids(xcodeProject);
      for (const key of appConfigUuids) {
        const entry = configurations[key];
        if (entry && typeof entry === 'object' && entry.buildSettings && entry.buildSettings.IPHONEOS_DEPLOYMENT_TARGET) {
          const currentTarget = String(entry.buildSettings.IPHONEOS_DEPLOYMENT_TARGET);
          if (compareVersions(currentTarget, iosDeploymentTarget) < 0) {
            const isQuoted = /^".*"$/.test(currentTarget.trim());
            entry.buildSettings.IPHONEOS_DEPLOYMENT_TARGET = isQuoted
              ? `"${String(iosDeploymentTarget)}"`
              : String(iosDeploymentTarget);
          }
        }
      }
      return modConfig;
    });

    config = withPodfileProperties(config, (modConfig) => {
      modConfig.modResults['ios.deploymentTarget'] = maxVersion(
        modConfig.modResults['ios.deploymentTarget'],
        iosDeploymentTarget
      );
      return modConfig;
    });

    config = withPodfile(config, (modConfig) => {
      const resolved = validateAndResolveIosArtifacts(
        modConfig.modRequest.projectRoot,
        modConfig.modRequest.platformProjectRoot,
        {
          iosXcframeworkPath,
          iosPodspecPath,
          iosFrameworkName,
          allowMissingArtifacts: isAllowMissing(),
        }
      );
      if (resolved.missing) {
        console.warn(
          `[expo-unreal-embed] ${resolved.missingReason}; skipping Podfile UnrealEngine pod injection because allowMissingArtifacts is enabled.`
        );
        modConfig.modResults.contents = removeManagedPodfileBlock(modConfig.modResults.contents);
        return modConfig;
      }
      modConfig.modResults.contents = updatePodfileContents(modConfig.modResults.contents, iosFrameworkName);
      return modConfig;
    });

    config = withDangerousMod(config, [
      'ios',
      async (modConfig) => {
        const resolved = validateAndResolveIosArtifacts(
          modConfig.modRequest.projectRoot,
          modConfig.modRequest.platformProjectRoot,
          {
            iosXcframeworkPath,
            iosPodspecPath,
            iosFrameworkName,
            allowMissingArtifacts: isAllowMissing(),
          }
        );
        if (resolved.missing) {
          console.warn(
            `[expo-unreal-embed] ${resolved.missingReason}; skipping XCFramework copy because allowMissingArtifacts is enabled.`
          );
          return modConfig;
        }

        fs.mkdirSync(resolved.destDir, { recursive: true });
        copyDirectoryAtomically(resolved.srcXcf, resolved.destXcf, `${iosFrameworkName}.xcframework`);
        if (!resolved.samePodspec) {
          fs.copyFileSync(resolved.srcPodspec, resolved.destPodspec);
        }

        return modConfig;
      },
    ]);
  }

  return config;
}

module.exports = withUnrealEngine;
