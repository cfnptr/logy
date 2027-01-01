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
#include "mpio/os.h"
#include "mpio/file.h"
#include "mpio/directory.h"
#include "mpmt/sync.h"
#include "mpmt/thread.h"
#include "mpmt/atomic.h"

#include <time.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#if _WIN32
#define ANSI_NAME_COLOR ""
#define ANSI_RESET_COLOR ""
#else
#define ANSI_NAME_COLOR "\e[0;90m"
#define ANSI_RESET_COLOR "\e[0m"
#endif

// TODO: use ENABLE_VIRTUAL_TERMINAL_PROCESSING on windows

struct Logger_T
{
	char* directoryPath;
	char* filePath;
	Mutex mutex;
	FILE* logFile;
	Thread rotationThread;
	double rotationTime;
	LogLevel level;
	bool logToStdout;
	atomic_int8 isRotating;
};

//**********************************************************************************************************************
inline static char* createLogFilePath(const char* directoryPath, bool useRotation)
{
	assert(directoryPath);

	const char* fileName;
	int fileNameLength;
	char nameBuffer[48];

	if (useRotation)
	{
		time_t rawTime;
		time(&rawTime);

		#if __linux__ || __APPLE__
		struct tm timeInfo = *localtime(&rawTime);
		#elif _WIN32
		struct tm timeInfo;
		if (gmtime_s(&timeInfo, &rawTime) != 0) abort();
		#else
		#error Unknown operating system
		#endif

		fileNameLength = snprintf(nameBuffer, 48,
			"log_%d-%02d-%02d_%02d-%02d-%02d.txt",
			timeInfo.tm_year + 1900, timeInfo.tm_mon + 1, timeInfo.tm_mday, 
			timeInfo.tm_hour, timeInfo.tm_min, timeInfo.tm_sec);
		if (fileNameLength <= 0) return NULL;
		fileName = nameBuffer;
	}
	else
	{
		fileName = SOLO_LOG_FILE_NAME;
		fileNameLength = 7;
	}

	size_t directoryPathLength = strlen(directoryPath);

	char* filePath = malloc((2 + directoryPathLength + fileNameLength) * sizeof(char));
	if (!filePath) return NULL;

	memcpy(filePath, directoryPath, directoryPathLength * sizeof(char));
	filePath[directoryPathLength] = '/';
	memcpy(filePath + directoryPathLength + 1, fileName, fileNameLength * sizeof(char));
	filePath[directoryPathLength + 1 + fileNameLength] = '\0';
	return filePath;
}
inline static void compressLogFile(Logger logger, const char* filePath)
{
	assert(logger);
	assert(filePath);

	size_t filePathLength = strlen(filePath);
	char* archive = malloc((filePathLength + 8) * sizeof(char));
	if (!archive)
	{
		if (logger->logFile)
			logMessage(logger, ERROR_LOG_LEVEL, "Failed to allocate a log file archive string.");
		return;
	}

	memcpy(archive, filePath, filePathLength);
	memcpy(archive + filePathLength, ".tar.gz", 7);
	archive[filePathLength + 7] = '\0';

	int result = executeFile("tar", "-czf", archive, filePath, NULL);
	free(archive);

	if (result != 0)
	{
		if (logger->logFile)
			logMessage(logger, ERROR_LOG_LEVEL, "Failed to archive log file.");
		return;
	}

	remove(filePath);
}

//**********************************************************************************************************************
static void onRotationUpdate(void* argument)
{
	assert(argument);
	setThreadName("LOG");

	Logger logger = (Logger)argument;
	Mutex mutex = logger->mutex;
	const char* directoryPath = logger->directoryPath;
	double timeDelay = getCurrentClock() + logger->rotationTime;

	while (atomicLoad8(&logger->isRotating))
	{
		double currentTime = getCurrentClock();

		if (currentTime > timeDelay)
		{
			lockMutex(mutex);

			char* newFilePath = createLogFilePath(directoryPath, true);
			if (!newFilePath)
			{
				unlockMutex(mutex);
				logMessage(logger, ERROR_LOG_LEVEL, "Failed to allocate a new log file path string.");
				timeDelay = currentTime + logger->rotationTime;
				continue;
			}

			FILE* newLogFile = openFile(newFilePath, "wx");
			if (!newLogFile)
			{
				unlockMutex(mutex);
				logMessage(logger, ERROR_LOG_LEVEL, "Failed to open a new log file.");
				timeDelay = currentTime + logger->rotationTime;
				free(newFilePath);
				continue;
			}

			char* oldFilePath = logger->filePath;
			logger->filePath = newFilePath;
			closeFile(logger->logFile);
			logger->logFile = newLogFile;
			timeDelay = currentTime + logger->rotationTime;
			unlockMutex(mutex);

			compressLogFile(logger, oldFilePath);
			free(oldFilePath);
		}

		sleepThread(0.001);
	}

	lockMutex(mutex);
	closeFile(logger->logFile);
	logger->logFile = NULL;
	compressLogFile(logger, logger->filePath);
	unlockMutex(mutex);
}

//**********************************************************************************************************************
LogyResult createLogger(const char* _directoryPath, LogLevel level, bool logToStdout,
	double rotationTime, bool isAppDataDirectory, Logger* logger)
{
	assert(_directoryPath);
	assert(level < LOG_LEVEL_COUNT);
	assert(rotationTime >= 0.0);
	assert(logger);

	Logger loggerInstance = calloc(1, sizeof(Logger_T));
	if (!loggerInstance) return FAILED_TO_ALLOCATE_LOGY_RESULT;

	loggerInstance->rotationTime = rotationTime;
	loggerInstance->level = level;
	loggerInstance->logToStdout = logToStdout;

	size_t directoryPathLength = strlen(_directoryPath);

	assert(directoryPathLength == 0 || (directoryPathLength > 0 &&
		_directoryPath[directoryPathLength - 1] != '/' &&
		_directoryPath[directoryPathLength - 1] != '\\'));

	char* directoryPath;
	if (isAppDataDirectory)
	{
		directoryPath = getAppDataDirectory(_directoryPath, false);
		if (!directoryPath)
		{
			destroyLogger(loggerInstance);
			return FAILED_TO_GET_DIRECTORY_LOGY_RESULT;
		}
		loggerInstance->directoryPath = directoryPath;
	}
	else
	{
		size_t pathLength = directoryPathLength + 1;
		directoryPath = malloc(pathLength * sizeof(char));
		if (!directoryPath)
		{
			destroyLogger(loggerInstance);
			return FAILED_TO_ALLOCATE_LOGY_RESULT;
		}
		loggerInstance->directoryPath = directoryPath;

		memcpy(directoryPath, _directoryPath, directoryPathLength * sizeof(char));
		directoryPath[directoryPathLength] = '\0';
	}

	createDirectory(directoryPath);

	char* filePath = createLogFilePath(directoryPath, rotationTime > 0.0);
	if (!filePath)
	{
		destroyLogger(loggerInstance);
		return FAILED_TO_ALLOCATE_LOGY_RESULT;
	}
	loggerInstance->filePath = filePath;

	Mutex mutex = createMutex();
	if (!mutex)
	{
		destroyLogger(loggerInstance);
		return FAILED_TO_ALLOCATE_LOGY_RESULT;
	}
	loggerInstance->mutex = mutex;

	FILE* logFile = openFile(filePath, "w");
	if (!logFile)
	{
		destroyLogger(loggerInstance);
		return FAILED_TO_OPEN_FILE_LOGY_RESULT;
	}
	loggerInstance->logFile = logFile;

	if (rotationTime > 0.0)
	{
		loggerInstance->isRotating = 1;
	
		Thread rotationThread = createThread(onRotationUpdate, loggerInstance);
		if (!rotationThread)
		{
			destroyLogger(loggerInstance);
			return FAILED_TO_ALLOCATE_LOGY_RESULT;
		}
		loggerInstance->rotationThread = rotationThread;
	}
	else
	{
		loggerInstance->rotationThread = NULL;
	}

	*logger = loggerInstance;
	return SUCCESS_LOGY_RESULT;
}
void destroyLogger(Logger logger)
{
	if (!logger) return;

	Thread rotationThread = logger->rotationThread;
	if (rotationThread)
	{
		atomicStore8(&logger->isRotating, 0);
		joinThread(rotationThread);
		destroyThread(rotationThread);
	}

	if (logger->logFile)
		closeFile(logger->logFile);

	destroyMutex(logger->mutex);
	free(logger->filePath);
	free(logger->directoryPath);
	free(logger);
}

//**********************************************************************************************************************
const char* getLoggerDirectoryPath(Logger logger)
{
	assert(logger);
	return logger->directoryPath;
}
const char* getLoggerFilePath(Logger logger)
{
	assert(logger);
	Mutex mutex = logger->mutex;
	lockMutex(mutex);
	const char* filePath = logger->filePath;
	unlockMutex(mutex);
	return filePath;
}
double getLoggerRotationTime(Logger logger)
{
	assert(logger);
	return logger->rotationTime;
}
bool isLoggerRotating(Logger logger)
{
	assert(logger);
	return atomicLoad8(&logger->isRotating);
}

LogLevel getLoggerLevel(Logger logger)
{
	assert(logger);
	Mutex mutex = logger->mutex;
	lockMutex(mutex);
	LogLevel level = logger->level;
	unlockMutex(mutex);
	return level;
}
void setLoggerLevel(Logger logger, LogLevel level)
{
	assert(logger);
	assert(level <= ALL_LOG_LEVEL);
	Mutex mutex = logger->mutex;
	lockMutex(mutex);
	logger->level = level;
	unlockMutex(mutex);
}

bool getLoggerLogToStdout(Logger logger)
{
	assert(logger);
	Mutex mutex = logger->mutex;
	lockMutex(mutex);
	bool logToStdout = logger->logToStdout;
	unlockMutex(mutex);
	return logToStdout;
}
void setLoggerLogToStdout(Logger logger, bool logToStdout)
{
	assert(logger);
	Mutex mutex = logger->mutex;
	lockMutex(mutex);
	logger->logToStdout = logToStdout;
	unlockMutex(mutex);
}

//**********************************************************************************************************************
void logMessageVA(Logger logger, LogLevel level, const char* fmt, va_list args)
{
	assert(logger);
	assert(level < ALL_LOG_LEVEL);
	assert(fmt);

	Mutex mutex = logger->mutex;
	lockMutex(mutex);

	if (level > logger->level)
	{
		unlockMutex(mutex);
		return;
	}

	struct tm timeInfo = { 0 };

	#if __linux__ || __APPLE__
	struct timespec now;
	if (clock_gettime(CLOCK_REALTIME, &now) != 0 || !gmtime_r(&now.tv_sec, &timeInfo))
	{
		unlockMutex(mutex);
		return;
	}
	int milliseconds = (int)(now.tv_nsec / 1000000L);
	#elif _WIN32
	SYSTEMTIME now;
	GetSystemTime(&now);
	timeInfo.tm_year = now.wYear - 1900;
	timeInfo.tm_mon = now.wMonth - 1;
	timeInfo.tm_mday = now.wDay;
	timeInfo.tm_hour = now.wHour;
	timeInfo.tm_min = now.wMinute;
	timeInfo.tm_sec = now.wSecond;
	int milliseconds = now.wMilliseconds;
	#endif

	char threadName[16];
	getThreadName(threadName, 16);

	if (logger->logToStdout)
	{
		#if _WIN32
		const char* color = "";
		#else
		const char* color;
		switch (level)
		{
		default: color = "\e[0;37m"; break;
		case FATAL_LOG_LEVEL: color = "\e[0;31m"; break;
		case ERROR_LOG_LEVEL: color = "\e[0;91m"; break;
		case WARN_LOG_LEVEL: color = "\e[0;93m"; break;
		case DEBUG_LOG_LEVEL: color = "\e[0;92m"; break;
		case TRACE_LOG_LEVEL: color = "\e[0;94m"; break;
		}
		#endif

		int result = printf("[" ANSI_NAME_COLOR "%d-%02d-%02d %02d:%02d:%02d.%03d"
			ANSI_RESET_COLOR "] [" ANSI_NAME_COLOR "%s"
			ANSI_RESET_COLOR "] [%s%s" ANSI_RESET_COLOR "]: ",
			timeInfo.tm_year + 1900, timeInfo.tm_mon + 1,
			timeInfo.tm_mday, timeInfo.tm_hour,
			timeInfo.tm_min, timeInfo.tm_sec, milliseconds,
			threadName, color, logLevelToString(level));

		if (result > 0)
		{
			va_list stdArgs;
			va_copy(stdArgs, args);
			vfprintf(stdout, fmt, stdArgs);
			va_end(stdArgs);

			fputc('\n', stdout);
			fflush(stdout);
		}
	}

	FILE* logFile = logger->logFile;

	int result = fprintf(logFile, "[%d-%02d-%02d %02d:%02d:%02d.%03d] [%s] [%s]: ",
		timeInfo.tm_year + 1900, timeInfo.tm_mon + 1,
		timeInfo.tm_mday, timeInfo.tm_hour,
		timeInfo.tm_min, timeInfo.tm_sec, milliseconds,
		threadName, logLevelToString(level));

	if (result <= 0)
	{
		unlockMutex(mutex);
		return;
	}

	result = vfprintf(logFile, fmt, args);
	if (result <= 0)
	{
		unlockMutex(mutex);
		return;
	}

	fputc('\n', logFile);
	fflush(logFile);
	unlockMutex(mutex);
}
void logMessage(Logger logger, LogLevel level, const char* fmt, ...)
{
	assert(logger);
	assert(level < ALL_LOG_LEVEL);
	assert(fmt);
	va_list args;
	va_start(args, fmt);
	logMessageVA(logger, level, fmt, args);
	va_end(args);
}
