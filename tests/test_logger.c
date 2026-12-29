// SPDX-License-Identifier: Apache-2.0

#include "logy/logger.h"
#include "mpio/file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_DIRECTORY "test-logger"
#define TEST_LOG_FILE TEST_DIRECTORY "/" SOLO_LOG_FILE_NAME

inline static bool testLogMessages(FILE* file)
{
	const char* const expected[] =
	{
		"[ERROR]: first\n",
		"[INFO]: value 42\n",
		"[DEBUG]: name Logy\n",
	};

	char line[256];
	for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++)
	{
		if (!fgets(line, sizeof(line), file) || !strstr(line, expected[i]))
		{
			printf("Expected log line ending in %s", expected[i]);
			return false;
		}
	}
	if (fgetc(file) != EOF || ferror(file))
	{
		printf("Expected end of log file.\n");
		return false;
	}
	return true;
}

int main(void)
{
	Logger logger;
	LogyResult result = createLogger(TEST_DIRECTORY, INFO_LOG_LEVEL, false, 0.0, false, &logger);
	if (result != SUCCESS_LOGY_RESULT)
	{
		printf("Failed to create logger: %s.\n", logyResultToString(result));
		return EXIT_FAILURE;
	}

	logMessage(logger, DEBUG_LOG_LEVEL, "filtered");
	logMessage(logger, ERROR_LOG_LEVEL, "first");
	logMessage(logger, INFO_LOG_LEVEL, "value %d", 42);
	setLoggerLevel(logger, DEBUG_LOG_LEVEL);
	setLoggerLogToStdout(logger, true);
	logMessage(logger, DEBUG_LOG_LEVEL, "name %s", "Logy");
	setLoggerLevel(logger, OFF_LOG_LEVEL);
	logMessage(logger, ERROR_LOG_LEVEL, "filtered");
	destroyLogger(logger);

	FILE* file = openFile(TEST_LOG_FILE, "r");
	if (!file)
	{
		printf("Failed to open " TEST_LOG_FILE ".\n");
		return EXIT_FAILURE;
	}
	bool success = testLogMessages(file);
	closeFile(file);
	remove(TEST_LOG_FILE);
	return success ? EXIT_SUCCESS : EXIT_FAILURE;
}
