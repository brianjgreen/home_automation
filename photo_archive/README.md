
# Photo Archive Manager

A lightweight, robust Python utility that scans a source directory for photos, extracts metadata, and organizes them into a structured Year/Month hierarchy in an archive directory. It uses SHA-256 content hashing to ensure zero duplicate images, even if filenames differ.

## Features

- **Smart Organization**: Automatically sorts photos into `Archive/YYYY/MM/` folders.
- **EXIF-First Dating**: Uses `exiftool` to read `DateTimeOriginal`. Falls back to file modification time if metadata is missing.
- **Content-Based De-duplication**: Uses SHA-256 hashing and a SQLite database to prevent importing the same photo twice, regardless of filename.
- **Collision Protection**: If two different photos share a filename (e.g., `IMG_0001.jpg` from two different cameras), it automatically renames the second one (e.g., `IMG_0001_1.jpg`) to prevent data loss.
- **Config-Driven**: All paths and settings are managed via `config.json`.
- **Safe Execution**: Includes a `--dry-run` mode to simulate moves without touching files.
- **Logging**: Maintains a detailed log of all actions, skips, and errors.

## Prerequisites

1. **Python 3.11+**
2. **ExifTool**: Required for high-accuracy metadata extraction.
   - **Ubuntu/Debian**: `sudo apt install libimage-exiftool-perl`
   - **macOS**: `brew install exiftool`

## ⚙️ Configuration

Instead of passing paths via command line, create a `config.json` file in the script directory.

```json
{
    "src_dir": "/path/to/your/imports",
    "dest_dir": "/path/to/your/archive",
    "db_name": ".photo_index.db",
    "log_file": "archive.log",
    "allowed_extensions": [".jpg", ".jpeg", ".png", ".heic", ".cr2", ".nef"],
    "dry_run": false
}
```

| Key | Description |
| :--- | :--- |
| `src_dir` | The directory to scan for new photos (recursive). |
| `dest_dir` | The root directory where the Year/Month archive will be built. |
| `db_name` | The SQLite database filename (stored inside `dest_dir`). |
| `log_file` | The filename for the execution log. |
| `allowed_extensions` | A list of file extensions to process. |
| `dry_run` | If `true`, no files will be moved; only logs will be generated. |

## 🚀 Usage

### 1. Simulation (Recommended)
Always run a dry run first to see what *would* happen:
```bash
python3 archive.py --dry-run
```

### 2. Standard Run
Uses the default `config.json` in the current directory:
```bash
python3 archive.py
```

### 3. Custom Config Path
If your config is located elsewhere:
```bash
python3 archive.py --config /path/to/my_config.json
```

## Automation (Cron)

To run the archive automatically every night at 2:00 AM, add this to your `crontab -e`:

```cron
0 2 * * * /usr/bin/python3 /home/user/photo_archive/archive.py --config /home/user/photo_archive/config.json
```

## Logic Flow

1. **Scan**: Recursively finds files matching `allowed_extensions`.
2. **Hash**: Generates a SHA-256 hash of the file content.
3. **Check**: Queries SQLite DB. If hash exists, skip file.
4. **Date**: 
    - Try `exiftool` (DateTimeOriginal).
    - Fallback to File `mtime`.
5. **Move**: 
    - Creates `YYYY/MM` folders if they don't exist.
    - Checks for filename collisions in destination; renames if necessary.
    - Moves file and updates SQLite index.

## License
MIT
