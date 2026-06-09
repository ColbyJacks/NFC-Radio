#!/usr/bin/env python3
"""
spotDL Batch Downloader
-----------------------
Reads Spotify URLs from a text file and downloads them sequentially
by calling spotdl directly. This avoids encoding and filename parsing
issues in Windows.
"""

import subprocess
import os
import sys

def read_urls(filename):
    """Reads URLs from a file, automatically detecting the text encoding."""
    if not os.path.exists(filename):
        print(f"Error: File '{filename}' not found.")
        sys.exit(1)
        
    # Try different common Windows text encodings
    encodings = ["utf-8-sig", "utf-8", "utf-16", "cp1252"]
    urls = []
    
    for encoding in encodings:
        try:
            with open(filename, "r", encoding=encoding) as f:
                content = f.read()
                # Split lines and filter out empty ones
                urls = [line.strip() for line in content.splitlines() if line.strip()]
                # Verify we got valid Spotify links
                if urls and any("spotify.com" in url for url in urls):
                    print(f"[File] Successfully read {len(urls)} URLs using {encoding} encoding.")
                    return urls
        except (UnicodeDecodeError, ValueError):
            continue
            
    # Fallback if nothing matched
    print("Error: Could not decode the file format. Try creating the text file in UTF-8.")
    sys.exit(1)

def main():
    target_file = "top_100_tracks.txt"
    print(f"=== Starting Batch Download for: {target_file} ===")
    
    urls = read_urls(target_file)
    total = len(urls)
    
    print(f"[Download] Starting batch download of {total} tracks...")
    
    for idx, url in enumerate(urls, 1):
        print("\n" + "="*50)
        print(f"[{idx}/{total}] Downloading: {url}")
        print("="*50)
        
        # Run spotdl download command for the specific URL
        cmd = [sys.executable, "-m", "spotdl", "download", url]
        try:
            # We run it synchronously and stream the output to the console
            result = subprocess.run(cmd, check=False)
            if result.returncode != 0:
                print(f"[Warning] spotdl returned error code {result.returncode} for track {idx}.")
        except Exception as e:
            print(f"[Error] Failed to execute download command: {e}")
            
    print("\n=== Batch Download Completed! ===")

if __name__ == "__main__":
    main()
