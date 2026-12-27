// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

using System;
using System.IO;
using EpicGames.Core;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace UnrealBuildTool.Tests
{
	[TestClass]
	public class ConfigFileTests
	{
		#region -- Test Context --

		private const string TEST_FILE_NAME = "ConfigFileTest.ini";

		private class TestConfigFile : IDisposable
		{
			internal string? TemporaryFile { get; private set; }

			internal TestConfigFile(string fileName, string contents)
			{
				try
				{
					TemporaryFile = Path.Combine(System.IO.Path.GetTempPath(), Guid.NewGuid().ToString() + "_" + fileName);
					using (StreamWriter writer = new(TemporaryFile))
					{
						writer.Write(contents);
					}
				}
				catch (Exception)
				{
					TemporaryFile = null;
				}
			}

			public void Dispose()
			{
				if (!String.IsNullOrEmpty(TemporaryFile) && File.Exists(TemporaryFile))
				{
					File.Delete(TemporaryFile);
				}
			}
		}

		#endregion

		[TestMethod]
		[DataRow("\r\n", DisplayName = "Preserve quoted values from CRLF input")]
		[DataRow("\n", DisplayName = "Preserve quoted values from LF input")]
		public void ConfigFileTestsQuotations(string newline)
		{
			const string TestSection = "MySection";
			const string TestValue = "https://www.unrealengine.com/";

			string[] lines = { $"[{TestSection}]", $"Name=\"{TestValue}\"", "+Paths=\"Folder Name\"", "Empty=\"\"", "Plain=Text" };
			string testContents = String.Join(newline, lines);

			using (TestConfigFile temporaryConfigFile = new(TEST_FILE_NAME, testContents))
			{
				string? testFilePath = temporaryConfigFile.TemporaryFile;

				Assert.IsFalse(String.IsNullOrEmpty(testFilePath), "Unable to generate a test file.");

				FileReference configFileLocation = new(testFilePath);

				Assert.IsTrue(FileReference.Exists(configFileLocation), "Unable to acquire a test file.");
				ConfigFile configFile = new(configFileLocation);
				Assert.IsTrue(configFile.TryGetSection(TestSection, out ConfigFileSection? section));
				Assert.IsTrue(section.TryGetLine("Name", out ConfigLine? name));
				Assert.AreEqual(TestValue, name.Value);

				FileReference.MakeWriteable(configFileLocation);
				configFile.Write(configFileLocation);
				string first = File.ReadAllText(testFilePath);
				Assert.AreEqual(String.Join(Environment.NewLine, lines), first.TrimEnd('\r', '\n'));

				configFile.Write(configFileLocation);
				Assert.AreEqual(first, File.ReadAllText(testFilePath));
				Assert.AreEqual(TestValue, name.Value);
			}
		}
	}
}
