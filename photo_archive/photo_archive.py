#!/usr/bin/env python3

import argparse
import hashlib
import sqlite3
from pathlib import Path
from typing import Optional

# Requires Python 3.11+
DB_FILENAME = ".photo_index.db"

def get_db_connection(archive_dir: Path) -> sqlite3.Connection:
    db_path = archive_dir / DB_FILENAME
    if not db_path.exists():
        raise FileNotFoundError(f"Database not found: {db_path}. Is {archive_dir} an archive directory?")
    conn = sqlite3.connect(db_path)
    return conn

def compute_file_hash(path: Path) -> str:
    """Compute SHA-256 using optimized file_digest."""
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def is_duplicate(conn: sqlite3.Connection, file_hash: str) -> Optional[str]:
    cursor = conn.cursor()
    cursor.execute("SELECT file_path FROM photo_index WHERE hash = ?", (file_hash,))
    row = cursor.fetchone()
    return row[0] if row else None

def main():
    parser = argparse.ArgumentParser(
        description="Check if photos in an import directory are already in the archive."
    )
    parser.add_argument("import_dir", type=Path, help="Source directory to check")
    parser.add_argument("archive_dir", type=Path, help="Archive directory containing the index")

    args = parser.parse_args()

    if not args.archive_dir.is_dir():
        print(f"Error: Archive directory {args.archive_dir} does not exist or is not a directory.")
        return

    try:
        conn = get_db_connection(args.archive_dir)
    except FileNotFoundError as e:
        print(e)
        return

    try:
        missing_files = []
        found_count = 0
        missing_count = 0
        
        print(f"Checking files in {args.import_dir} against {args.archive_dir}...")
        
        # Collect all files first to get a total count for progress/summary
        files_to_check = [p for p in args.import_dir.rglob("*") if p.is_file() and p.name != ".DS_Store"]
        
        for path in files_to_check:
            try:
                file_hash = compute_file_hash(path)
                existing_path = is_duplicate(conn, file_hash)
                
                if existing_path:
                    print(f"FOUND: {path.relative_to(args.import_dir)} (exists at {existing_path})")
                    found_count += 1
                else:
                    rel_path = path.relative_to(args.import_dir)
                    print(f"MISSING: {rel_path}")
                    missing_files.append(rel_path)
                    missing_count += 1
            except Exception as e:
                print(f"ERROR: Could not process {path.name}: {e}")
        
        print(f"\nSummary:")
        print(f"  Total files checked: {found_count + missing_count}")
        print(f"  Found in archive:    {found_count}")
        print(f"  Missing from archive: {missing_count}")

        if missing_count > 0:
            print("\nMissing files:")
            for f in missing_files:
                print(f"  - {f}")
            exit(1)
        else:
            exit(0)

    finally:
        conn.close()

if __name__ == "__main__":
    main()

