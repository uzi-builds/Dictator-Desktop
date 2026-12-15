"""Модуль чтения и валидации конфигурации из JSON-файла."""

import json
from pathlib import Path
from typing import Any, Dict, Union


class ConfigError(Exception):
    """Базовое исключение модуля конфигурации."""


def validate_config(data: dict) -> dict:
    """Валидирует загруженный словарь конфигурации и возвращает его же.

    Обязательные поля:
        host — непустая строка без учёта пробелов;
        port — целое число (не bool) в диапазоне 1..65535.
    """
    if not isinstance(data, dict):
        raise ConfigError("Конфигурация должна быть объектом (dict).")

    if "host" not in data:
        raise ConfigError("Отсутствует обязательное поле: host.")

    host = data["host"]
    if not isinstance(host, str) or not host.strip():
        raise ConfigError("Поле host должно быть непустой строкой.")

    if "port" not in data:
        raise ConfigError("Отсутствует обязательное поле: port.")

    port = data["port"]
    if isinstance(port, bool) or not isinstance(port, int):
        raise ConfigError("Поле port должно быть целым числом.")
    if not (1 <= port <= 65535):
        raise ConfigError("Поле port должно быть в диапазоне от 1 до 65535.")

    return data


def load_config(path: Union[str, Path]) -> dict:
    """Читает JSON-файл по пути и валидирует обязательные поля."""
    file_path = Path(path)

    if not file_path.exists():
        raise ConfigError(f"Файл конфигурации не найден: {file_path}")

    try:
        text = file_path.read_text(encoding="utf-8")
    except OSError as exc:
        raise ConfigError(f"Не удалось прочитать файл конфигурации: {exc}") from exc

    try:
        data: Any = json.loads(text)
    except json.JSONDecodeError as exc:
        raise ConfigError(f"Некорректный JSON в файле конфигурации: {exc}") from exc

    if not isinstance(data, dict):
        raise ConfigError("Верхний уровень JSON должен быть объектом (dict).")

    return validate_config(data)
