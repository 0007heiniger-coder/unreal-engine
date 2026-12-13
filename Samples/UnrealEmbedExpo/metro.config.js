const path = require('path');
const { getDefaultConfig } = require('expo/metro-config');

const projectRoot = __dirname;
const embedPackageRoot = path.resolve(projectRoot, '../../Extras/UnrealEmbed/expo-unreal-embed');

const config = getDefaultConfig(projectRoot);
config.watchFolders = [embedPackageRoot];
config.resolver.nodeModulesPaths = [path.resolve(projectRoot, 'node_modules')];
config.resolver.extraNodeModules = {
  'expo-unreal-embed': embedPackageRoot,
};

module.exports = config;
