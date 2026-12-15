"""Тесты для модуля config_reader."""

import json

import pytest

from config_reader import load_config, validate_config, ConfigError


def _write_json(tmp_path, payload):
    path = tmp_path / "config.json"
    if isinstance(payload, str):
        path.write_text(payload, encoding="utf-8")
    else:
        path.write_text(json.dumps(payload), encoding="utf-8")
    return path


@pytest.mark.parametrize("as_str", [True, False], ids=["str", "Path"])
def test_load_config_valid_returns_dict(tmp_path, as_str):
    path = _write_json(tmp_path, {"host": "localhost", "port": 8080})
    argument = str(path) if as_str else path

    result = load_config(argument)

    assert isinstance(result, dict)
    assert result == {"host": "localhost", "port": 8080}


def test_load_config_missing_file(tmp_path):
    missing = tmp_path / "does_not_exist.json"

    with pytest.raises(ConfigError):
        load_config(missing)


@pytest.mark.parametrize(
    "broken",
    ["{", '{"host": "localhost", "port": }', "", "not json"],
    ids=["unterminated", "missing_value", "empty", "garbage"],
)
def test_load_config_broken_json(tmp_path, broken):
    path = _write_json(tmp_path, broken)

    with pytest.raises(ConfigError):
        load_config(path)


def test_load_config_top_level_list(tmp_path):
    path = _write_json(tmp_path, ["host", "port"])

    with pytest.raises(ConfigError):
        load_config(path)


def test_load_config_top_level_scalar(tmp_path):
    path = _write_json(tmp_path, '"just a string"')

    with pytest.raises(ConfigError):
        load_config(path)


def test_load_config_missing_host(tmp_path):
    path = _write_json(tmp_path, {"port": 8080})

    with pytest.raises(ConfigError):
        load_config(path)


def test_load_config_missing_port(tmp_path):
    path = _write_json(tmp_path, {"host": "localhost"})

    with pytest.raises(ConfigError):
        load_config(path)


@pytest.mark.parametrize(
    "host",
    ["", "   ", "\t\n", 123, None, ["localhost"]],
    ids=["empty", "spaces", "whitespace", "int", "none", "list"],
)
def test_load_config_invalid_host(tmp_path, host):
    path = _write_json(tmp_path, {"host": host, "port": 8080})

    with pytest.raises(ConfigError):
        load_config(path)


@pytest.mark.parametrize(
    "port",
    ["8080", True, False, 0, 65536, -1, 1.5, None],
    ids=["string", "true", "false", "zero", "too_big", "negative", "float", "none"],
)
def test_load_config_invalid_port(tmp_path, port):
    path = _write_json(tmp_path, {"host": "localhost", "port": port})

    with pytest.raises(ConfigError):
        load_config(path)


@pytest.mark.parametrize("port", [1, 65535], ids=["min", "max"])
def test_load_config_port_boundaries(tmp_path, port):
    path = _write_json(tmp_path, {"host": "localhost", "port": port})

    result = load_config(path)

    assert result["port"] == port


def test_validate_config_success():
    data = {"host": "localhost", "port": 8080}

    assert validate_config(data) is data


@pytest.mark.parametrize("port", [1, 65535], ids=["min", "max"])
def test_validate_config_port_boundaries(port):
    data = {"host": "example.org", "port": port}

    assert validate_config(data) == data


@pytest.mark.parametrize(
    "data",
    [None, [], "config", 42],
    ids=["none", "list", "string", "int"],
)
def test_validate_config_not_dict(data):
    with pytest.raises(ConfigError):
        validate_config(data)


def test_validate_config_missing_host():
    with pytest.raises(ConfigError):
        validate_config({"port": 8080})


def test_validate_config_missing_port():
    with pytest.raises(ConfigError):
        validate_config({"host": "localhost"})


@pytest.mark.parametrize(
    "host",
    ["", "   ", 123, None],
    ids=["empty", "spaces", "int", "none"],
)
def test_validate_config_invalid_host(host):
    with pytest.raises(ConfigError):
        validate_config({"host": host, "port": 8080})


@pytest.mark.parametrize(
    "port",
    ["8080", True, False, 0, 65536, -1],
    ids=["string", "true", "false", "zero", "too_big", "negative"],
)
def test_validate_config_invalid_port(port):
    with pytest.raises(ConfigError):
        validate_config({"host": "localhost", "port": port})
