from db import database_url


def test_database_url_defaults_to_compose_port(monkeypatch):
    monkeypatch.delenv("DATABASE_URL", raising=False)
    monkeypatch.delenv("POSTGRES_PORT", raising=False)
    assert database_url() == "postgresql://condor:condor@localhost:5432/condor"


def test_database_url_follows_postgres_port(monkeypatch):
    monkeypatch.delenv("DATABASE_URL", raising=False)
    monkeypatch.setenv("POSTGRES_PORT", "5433")
    assert database_url() == "postgresql://condor:condor@localhost:5433/condor"


def test_explicit_database_url_wins(monkeypatch):
    monkeypatch.setenv("POSTGRES_PORT", "5433")
    monkeypatch.setenv("DATABASE_URL", "postgresql://u:p@db.example:6000/x")
    assert database_url() == "postgresql://u:p@db.example:6000/x"
