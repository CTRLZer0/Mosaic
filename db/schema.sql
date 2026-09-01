-- Mosaic compatibility database schema.
-- Tracks which APIs are forwarded, translated or reimplemented, plus known quirks
-- discovered through differential testing.

CREATE TABLE applications (
    bundle_identifier TEXT PRIMARY KEY,
    display_name      TEXT NOT NULL,
    min_macos_version TEXT NOT NULL,
    verdict           TEXT NOT NULL CHECK (verdict IN ('runs', 'partial', 'fails', 'unknown'))
);

CREATE TABLE frameworks (
    install_name     TEXT PRIMARY KEY,
    disposition      TEXT NOT NULL CHECK (disposition IN ('forward', 'translate', 'reimplement')),
    target_install   TEXT,
    notes            TEXT
);

CREATE TABLE symbols (
    framework        TEXT NOT NULL REFERENCES frameworks(install_name),
    symbol_name      TEXT NOT NULL,
    present_on_ios   INTEGER NOT NULL DEFAULT 0,
    shim_required    INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (framework, symbol_name)
);

CREATE TABLE quirks (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    bundle_identifier TEXT REFERENCES applications(bundle_identifier),
    description      TEXT NOT NULL,
    workaround       TEXT,
    discovered_by    TEXT NOT NULL DEFAULT 'difftest'
);
