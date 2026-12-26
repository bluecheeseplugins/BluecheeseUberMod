#!/bin/sh
# =============================================================================
#  Bluecheese UberMod — сборка VST3-плагина (macOS / Linux)
#  Настраивает проект через CMake, собирает плагин и DSP-тесты, прогоняет
#  тесты и печатает путь к готовому .vst3.
#
#  Подробная инструкция по всем ОС: BUILDING.txt
# =============================================================================
set -eu

# Всегда работаем из корня проекта (каталог, где лежит этот скрипт).
cd "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"

CONFIG=Release
BUILD_PLUGIN=ON
BUILD_TESTS=ON
CLEAN=0
JOBS=""
JUCE_DIR=${BLUECHEESE_JUCE_DIR:-}
GENERATOR=""

usage() {
    cat <<'EOF'
Использование: ./build.sh [опции]

  --release            сборка Release (по умолчанию)
  --debug              сборка Debug
  --tests-only         только DSP-тесты, без плагина (JUCE не нужен)
  --plugin-only        только плагин, без DSP-тестов
  --clean              удалить папку build/ перед конфигурацией
  -j N, --jobs N       параллельных заданий сборки (по умолчанию — все ядра)
  --juce-dir <путь>    локальная папка JUCE 8.0.4 вместо скачивания
  --generator <имя>    генератор CMake (например, Ninja)
  -h, --help           эта справка

Переменная окружения BLUECHEESE_JUCE_DIR задаёт папку JUCE по умолчанию.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help)      usage; exit 0 ;;
        --release)      CONFIG=Release ;;
        --debug)        CONFIG=Debug ;;
        --tests-only)   BUILD_PLUGIN=OFF ;;
        --plugin-only)  BUILD_TESTS=OFF ;;
        --clean)        CLEAN=1 ;;
        -j|--jobs)
            shift
            [ $# -gt 0 ] || { echo "Ошибка: --jobs требует число" >&2; exit 2; }
            JOBS=$1 ;;
        --jobs=*)       JOBS=${1#--jobs=} ;;
        --juce-dir)
            shift
            [ $# -gt 0 ] || { echo "Ошибка: --juce-dir требует путь" >&2; exit 2; }
            JUCE_DIR=$1 ;;
        --juce-dir=*)   JUCE_DIR=${1#--juce-dir=} ;;
        --generator)
            shift
            [ $# -gt 0 ] || { echo "Ошибка: --generator требует имя" >&2; exit 2; }
            GENERATOR=$1 ;;
        --generator=*)  GENERATOR=${1#--generator=} ;;
        *) echo "Неизвестный параметр: $1" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

if ! command -v cmake >/dev/null 2>&1; then
    echo "Ошибка: cmake не найден в PATH." >&2
    echo "Установите CMake >= 3.22 (macOS: brew install cmake; Linux: sudo apt install cmake)." >&2
    echo "См. BUILDING.txt." >&2
    exit 1
fi

# JUCE скачивается через FetchContent (нужны git и интернет), если не указан локальный путь.
if [ -z "$JUCE_DIR" ] && [ "$BUILD_PLUGIN" = ON ]; then
    if ! command -v git >/dev/null 2>&1; then
        echo "Предупреждение: git не найден — FetchContent не сможет скачать JUCE." >&2
        echo "Установите git или укажите локальную папку JUCE: --juce-dir <путь>." >&2
    fi
fi

# По умолчанию собираем всеми ядрами.
if [ -z "$JOBS" ]; then
    case "$(uname -s)" in
        Darwin) JOBS=$(sysctl -n hw.ncpu 2>/dev/null || echo 4) ;;
        *)      JOBS=$(nproc 2>/dev/null || echo 4) ;;
    esac
fi

BUILD_DIR=build
if [ "$CLEAN" = 1 ]; then
    rm -rf "$BUILD_DIR"
fi

# Собираем аргументы cmake в позиционных параметрах (корректно для путей с пробелами).
set -- -S . -B "$BUILD_DIR" "-DCMAKE_BUILD_TYPE=$CONFIG" \
       "-DBLUECHEESE_BUILD_PLUGIN=$BUILD_PLUGIN" \
       "-DBLUECHEESE_BUILD_TESTS=$BUILD_TESTS"
if [ -n "$GENERATOR" ]; then
    set -- "$@" -G "$GENERATOR"
fi
if [ -n "$JUCE_DIR" ]; then
    set -- "$@" "-DBLUECHEESE_JUCE_DIR=$JUCE_DIR"
fi
if [ -n "${JUCE_WEBVIEW2_PACKAGE_LOCATION:-}" ]; then
    set -- "$@" "-DJUCE_WEBVIEW2_PACKAGE_LOCATION=$JUCE_WEBVIEW2_PACKAGE_LOCATION"
fi

echo "==> Конфигурация ($CONFIG, plugin=$BUILD_PLUGIN, tests=$BUILD_TESTS, jobs=$JOBS)..."
cmake "$@"

echo "==> Сборка..."
cmake --build "$BUILD_DIR" --parallel "$JOBS"

if [ "$BUILD_TESTS" = ON ]; then
    echo "==> DSP-тесты..."
    ctest --test-dir "$BUILD_DIR" --output-on-failure
fi

if [ "$BUILD_PLUGIN" = ON ]; then
    echo "==> Готовый плагин:"
    find "$BUILD_DIR" -name "*.vst3" -print | while read -r vst3; do
        echo "    $vst3"
    done
    case "$(uname -s)" in
        Darwin) echo "Установка: cp -R <папка>.vst3 ~/Library/Audio/Plug-Ins/VST3/" ;;
        *)      echo "Установка: cp -R <папка>.vst3 ~/.vst3/" ;;
    esac
fi

echo "Готово."
