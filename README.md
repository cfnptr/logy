# LOGY

A [library](https://github.com/cfnptr/logy) providing generic API for messages **logging** across different platforms.

See the [documentation](https://cfnptr.github.io/logy)

## Features

* Logging to file, stdout
* Logging levels (fatal - trace)
* Log file rotation
* Multithreading safety
* C and C++ implementations
* Supports Windows, macOS and Linux

# Usage example

```cpp
void loggerExampleCPP()
{
    logy::Logger logger("logs", INFO_LOG_LEVEL);

    int someValue = 123;
    logger.log(INFO_LOG_LEVEL, "Logged value: %d", someValue);
}
```

```c
void loggerExampleC()
{
    Logger logger;
    LogyResult logyResult = createLogger("logs", INFO_LOG_LEVEL, true, 0.0, &logger);
    if (logyResult != SUCCESS_LOGY_RESULT) abort();

    int someValue = 123;
    logMessage(logger, INFO_LOG_LEVEL, "Logged value: %d", someValue);

    destroyLogger(logger);
}
```

## Build requirements

* C99 compiler
* C++17 compiler (optional)
* [Git 2.53+](https://git-scm.com/)
* [CMake 3.16+](https://cmake.org/)

Use building [instructions](BUILDING.md) to install all required tools and libraries.

### CMake options

| Name              | Description               | Default value |
|-------------------|---------------------------|---------------|
| LOGY_BUILD_SHARED | Build Logy shared library | `ON`          |
| LOGY_BUILD_TESTS  | Build Logy library tests  | `ON`          |

Tests are enabled by default only in standalone builds. Run `ctest -C Release` from the build directory after a Release build.

### CMake targets

| Name        | Description          | Windows | macOS    | Linux |
|-------------|----------------------|---------|----------|-------|
| logy-static | Static Logy library  | `.lib`  | `.a`     | `.a`  |
| logy-shared | Dynamic Logy library | `.dll`  | `.dylib` | `.so` |

## Cloning

```
git clone --recursive -j8 https://github.com/cfnptr/logy
```

## Building ![CI](https://github.com/cfnptr/logy/actions/workflows/cmake.yml/badge.svg)

* Windows: ```./scripts/build-release.bat```
* macOS / Linux: ```./scripts/build-release.sh```

## Third-party

* [mpio](https://github.com/cfnptr/mpio/) (Apache-2.0 License)
* [mpmt](https://github.com/cfnptr/mpmt/) (Apache-2.0 License)