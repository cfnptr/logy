// Copyright 2021-2027 Nikita Fediuchin. All rights reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "logy/logger.h"
#include "mpio/directory.h"
#include "mpio/file.h"
#include "mpio/os.h"
#include "mpmt/thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if _WIN32
#include <direct.h>
#include <io.h>
#include <process.h>
#else
#include <glob.h>
#include <unistd.h>
#endif

#define THREAD_MESSAGE_COUNT 32

static char testDirectory[64];
static char testFilePath[96];

inline static Logger createTestLogger(double rotationTime)
{
	Logger logger = NULL;
	LogyResult result = createLogger(testDirectory, INFO_LOG_LEVEL, false, rotationTime, false, &logger);
	if (result != SUCCESS_LOGY_RESULT)
		printf("Failed to create logger (%s).\n", logyResultToString(result));
	return logger;
}

inline static bool testLoggerSettings(void)
{
	Logger logger = createTestLogger(0.0);
	if (!logger)
		return false;

	bool result = true;
	if (strcmp(getLoggerDirectoryPath(logger), testDirectory) != 0)
	{
		printf("Invalid logger directory path.\n");
		result = false;
	}
	if (isLoggerRotating(logger) || getLoggerRotationTime(logger) != 0.0)
	{
		printf("Expected log rotation to be disabled.\n");
		result = false;
	}
	if (getLoggerLevel(logger) != INFO_LOG_LEVEL || getLoggerLogToStdout(logger))
	{
		printf("Invalid initial logger settings.\n");
		result = false;
	}

	setLoggerLevel(logger, DEBUG_LOG_LEVEL);
	setLoggerLogToStdout(logger, true);
	if (getLoggerLevel(logger) != DEBUG_LOG_LEVEL || !getLoggerLogToStdout(logger))
	{
		printf("Failed to update logger settings.\n");
		result = false;
	}
	destroyLogger(logger);
	if (remove(testFilePath) != 0)
	{
		printf("Failed to remove expected log file '%s'.\n", testFilePath);
		result = false;
	}
	return result;
}

inline static bool testInvalidDirectory(void)
{
	FILE* file = openFile(testFilePath, "w");
	if (!file)
	{
		printf("Failed to create the test file.\n");
		return false;
	}
	closeFile(file);

	Logger logger = NULL;
	LogyResult result = createLogger(testFilePath, INFO_LOG_LEVEL, false, 0.0, false, &logger);
	destroyLogger(logger);
	remove(testFilePath);
	if (result != FAILED_TO_OPEN_FILE_LOGY_RESULT)
	{
		printf("Expected a file open error, got '%s'.\n", logyResultToString(result));
		return false;
	}
	return true;
}

static void writeMessageVA(Logger logger, LogLevel level, const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	logMessageVA(logger, level, fmt, args);
	va_end(args);
}

inline static const char* getMessageText(const char* line)
{
	// Check the timestamp format without depending on the current time or thread name.
	const char format[] = "[####-##-## ##:##:##.###] [";
	for (size_t i = 0; i < sizeof(format) - 1; i++)
	{
		if (format[i] == '#' ? (line[i] < '0' || line[i] > '9') : line[i] != format[i])
			return NULL;
	}

	const char* message = strstr(line + sizeof(format) - 1, "] [");
	return message ? message + 2 : NULL;
}

inline static bool checkLogMessages(const char* filePath, const char* const* expected, size_t count)
{
	FILE* file = openFile(filePath, "r");
	if (!file)
	{
		printf("Failed to read log file '%s'.\n", filePath);
		return false;
	}

	char line[256];
	for (size_t i = 0; i < count; i++)
	{
		if (!fgets(line, sizeof(line), file))
		{
			printf("Missing log message at line %zu.\n", i + 1);
			closeFile(file);
			return false;
		}

		const char* message = getMessageText(line);
		if (!message || strcmp(message, expected[i]) != 0)
		{
			printf("Unexpected log message at line %zu. Expected '%s', got '%s'.\n", i + 1, expected[i], line);
			closeFile(file);
			return false;
		}
	}

	bool result = fgetc(file) == EOF && !ferror(file);
	if (!result)
		printf("Unexpected extra log messages or file read error.\n");
	closeFile(file);
	return result;
}

inline static bool testLogMessages(void)
{
	Logger logger = createTestLogger(0.0);
	if (!logger)
		return false;

	logMessage(logger, DEBUG_LOG_LEVEL, "Filtered debug message");
	logMessage(logger, INFO_LOG_LEVEL, "Value %d, %s", 42, "text");
	logMessage(logger, ERROR_LOG_LEVEL, "Progress %d%%", 75);

	setLoggerLevel(logger, OFF_LOG_LEVEL);
	logMessage(logger, FATAL_LOG_LEVEL, "Filtered fatal message");

	setLoggerLevel(logger, ALL_LOG_LEVEL);
	setLoggerLogToStdout(logger, true);
	writeMessageVA(logger, TRACE_LOG_LEVEL, "%s %d", "Trace", 123);
	destroyLogger(logger);

	const char* expected[] =
	{
		"[INFO]: Value 42, text\n",
		"[ERROR]: Progress 75%\n",
		"[TRACE]: Trace 123\n",
	};
	return checkLogMessages(testFilePath, expected, sizeof(expected) / sizeof(expected[0]));
}

static void writeThreadMessages(void* argument)
{
	for (int i = 0; i < THREAD_MESSAGE_COUNT; i++)
		logMessage((Logger)argument, INFO_LOG_LEVEL, "Worker %d", i);
}

inline static bool testConcurrentLogging(void)
{
	Logger logger = createTestLogger(0.0);
	if (!logger)
		return false;

	Thread thread = createThread(writeThreadMessages, logger);
	if (!thread)
	{
		printf("Failed to create logging thread.\n");
		destroyLogger(logger);
		return false;
	}

	for (int i = 0; i < THREAD_MESSAGE_COUNT; i++)
		logMessage(logger, INFO_LOG_LEVEL, "Main %d", i);
	joinThread(thread);
	destroyThread(thread);
	destroyLogger(logger);

	FILE* file = openFile(testFilePath, "r");
	if (!file)
	{
		printf("Failed to read concurrent log messages.\n");
		return false;
	}

	// Each writer must keep its own order, regardless of thread scheduling.
	int mainCount = 0, workerCount = 0;
	char line[256];
	while (fgets(line, sizeof(line), file))
	{
		const char* message = getMessageText(line);
		char mainMessage[64], workerMessage[64];
		snprintf(mainMessage, sizeof(mainMessage), "[INFO]: Main %d\n", mainCount);
		snprintf(workerMessage, sizeof(workerMessage), "[INFO]: Worker %d\n", workerCount);
		if (message && strcmp(message, mainMessage) == 0)
			mainCount++;
		else if (message && strcmp(message, workerMessage) == 0)
			workerCount++;
		else
		{
			printf("Unexpected concurrent log message '%s'.\n", line);
			closeFile(file);
			return false;
		}
	}

	bool result = !ferror(file) && mainCount == THREAD_MESSAGE_COUNT && workerCount == THREAD_MESSAGE_COUNT;
	if (!result)
		printf("Invalid message counts (main %d, worker %d).\n", mainCount, workerCount);
	closeFile(file);
	return result;
}

static bool findRotatingLog(char* filePath, size_t size)
{
	char pattern[96];
	snprintf(pattern, sizeof(pattern), "%s/log_*.txt", testDirectory);
	int length = -1;

	#if _WIN32
	struct _finddata_t entry;
	intptr_t search = _findfirst(pattern, &entry);
	if (search == -1)
		return false;
	length = snprintf(filePath, size, "%s/%s", testDirectory, entry.name);
	bool multiple = _findnext(search, &entry) == 0;
	_findclose(search);
	if (multiple)
		return false;
	#else
	glob_t matches = { 0 };
	if (glob(pattern, 0, NULL, &matches) == 0 && matches.gl_pathc == 1)
		length = snprintf(filePath, size, "%s", matches.gl_pathv[0]);
	globfree(&matches);
	#endif

	return length > 0 && (size_t)length < size;
}

inline static bool testLogRotation(void)
{
	// Exercise shutdown without waiting for a timed rotation.
	Logger logger = createTestLogger(3600.0);
	if (!logger)
		return false;

	bool result = isLoggerRotating(logger) && getLoggerRotationTime(logger) == 3600.0;
	if (!result)
		printf("Invalid rotating logger settings.\n");

	logMessage(logger, INFO_LOG_LEVEL, "Before shutdown");
	char filePath[128];
	bool found = findRotatingLog(filePath, sizeof(filePath));
	destroyLogger(logger);
	if (!found)
	{
		printf("Expected exactly one rotating log file in '%s'.\n", testDirectory);
		return false;
	}

	char archivePath[sizeof(filePath) + sizeof(".tar.gz") - 1];
	snprintf(archivePath, sizeof(archivePath), "%s.tar.gz", filePath);
	FILE* archive = openFile(archivePath, "rb");
	if (archive)
	{
		closeFile(archive);
		if (remove(filePath) == 0)
		{
			printf("Original log file still exists after archiving.\n");
			result = false;
		}

		char* args[] = { "tar", "-xzf", archivePath, filePath, NULL };
		if (executeFileA("tar", args) != 0)
		{
			printf("Failed to extract the archived log file.\n");
			result = false;
		}
		remove(archivePath);
	}
	else
	{
		char* args[] = { "tar", "--version", NULL };
		if (executeFileA("tar", args) == 0)
		{
			printf("Missing log archive after shutdown.\n");
			result = false;
		}
	}

	// If tar is unavailable the original log must still contain the message.
	const char* expected[] = { "[INFO]: Before shutdown\n" };
	result &= checkLogMessages(filePath, expected, 1);
	remove(filePath);
	return result;
}

int main(void)
{
	#if _WIN32
	int processId = _getpid();
	#else
	int processId = (int)getpid();
	#endif
	snprintf(testDirectory, sizeof(testDirectory), "logy-test-%d", processId);
	snprintf(testFilePath, sizeof(testFilePath), "%s/" SOLO_LOG_FILE_NAME, testDirectory);
	if (!createDirectory(testDirectory))
	{
		printf("Failed to create test directory '%s'.\n", testDirectory);
		return EXIT_FAILURE;
	}

	bool result = testInvalidDirectory();
	result &= testLoggerSettings();
	result &= testLogMessages();
	result &= testConcurrentLogging();
	result &= testLogRotation();

	remove(testFilePath);
	#if _WIN32
	int status = _rmdir(testDirectory);
	#else
	int status = rmdir(testDirectory);
	#endif
	if (status != 0)
	{
		printf("Failed to remove test directory '%s'.\n", testDirectory);
		result = false;
	}
	return result ? EXIT_SUCCESS : EXIT_FAILURE;
}
