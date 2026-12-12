### `README.md`

# photo_archive (C++23)

High-performance, SQLite-deduplicated photo archiving tool for Ubuntu Linux. Scans an import directory recursively, computes SHA-256 file digests via OpenSSL, extracts creation timestamps in-process via `libexiv2` (including HEIC/HEIF), and organizes unique files into `YYYY/MM` subdirectories.

## Key Optimizations Over the Python Version

* **Zero Subprocess Overhead:** Replaces per-file `exiftool` process spawning with in-process `libexiv2` calls (with `Exiv2::enableBMFF(true)` for Apple HEIC/HEIF files).
* **Hardware-Accelerated SHA-256:** Uses OpenSSL's `EVP` digest API with 64 KiB buffered reads to saturate disk I/O without high memory allocation.
* **Prepared SQLite Statements & WAL Mode:** Uses pre-compiled `sqlite3_stmt` queries and Write-Ahead Logging (`PRAGMA journal_mode=WAL`) for rapid duplicate lookups.
* **Cross-Filesystem Safe Moves:** Uses atomic `rename(2)` when source and archive reside on the same mount point, automatically falling back to `copy_file` + `remove` when moving across drives or partitions (`EXDEV`).

## Prerequisites (Ubuntu 24.04+)

Install a C++23-capable compiler (`g++-14` or `clang++-18`) and the development libraries for SQLite3, OpenSSL, and Exiv2:

```bash
sudo apt update
sudo apt install -y build-essential pkg-config \
    libsqlite3-dev libssl-dev libexiv2-dev
```

*(Note: On Ubuntu 22.04, install `g++-13` or `g++-14` from the `ubuntu-toolchain-r/test` PPA and pass `CXX=g++-14` to `make`.)*

## Build & Install

Compile with `-O3 -march=native -flto`:

```bash
make
```

Optionally install to `/usr/local/bin`:

```bash
sudo make install
```

## Usage

```bash
./photo_archive [--dry-run] <import_dir> <archive_dir>
```

### Examples

Simulate an import without modifying files or creating directories:

```bash
./photo_archive --dry-run ~/IncomingPhotos /mnt/archive/photos
```

Run the actual import and deduplication:

```bash
./photo_archive ~/IncomingPhotos /mnt/archive/photos
```

## Database Schema

The index is stored at `<archive_dir>/.photo_index.db` and is 100% compatible with the Python version's schema:

```sql
CREATE TABLE IF NOT EXISTS photo_index (
    hash TEXT PRIMARY KEY,
    file_path TEXT NOT NULL
);
```
