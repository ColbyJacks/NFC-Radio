#!/usr/bin/env python3
"""
Spotify Library Scraper
-----------------------
Fetches up to 1000 Saved Tracks (Liked Songs) from your Spotify account
using the credentials already configured in your ESP32's secrets.h.

Outputs a list of Spotify Track URLs to 'tracks_to_download.txt' which
can be downloaded as MP3s using the 'spotdl' tool.

Prerequisites:
  pip install requests
"""

import os
import re
import sys

# Ensure requests library is installed
try:
    import requests
except ImportError:
    print("Error: The 'requests' library is not installed.")
    print("Please install it by running: pip install requests")
    sys.exit(1)


def parse_secrets():
    """Locates and parses secrets.h to extract Spotify client credentials."""
    possible_paths = [
        os.path.join("NFC_Radio", "secrets.h"),
        "secrets.h",
        os.path.join("..", "NFC_Radio", "secrets.h")
    ]
    
    secrets_content = ""
    for path in possible_paths:
        if os.path.exists(path):
            print(f"[Config] Found secrets.h at: {path}")
            with open(path, "r", encoding="utf-8") as f:
                secrets_content = f.read()
                break
                
    if not secrets_content:
        print("Error: Could not locate 'secrets.h'.")
        print("Please run this script from the workspace directory containing 'secrets.h'.")
        sys.exit(1)

    try:
        client_id = re.search(r'SPOTIFY_CLIENT_ID\s*=\s*"([^"]+)"', secrets_content).group(1)
        client_secret = re.search(r'SPOTIFY_CLIENT_SECRET\s*=\s*"([^"]+)"', secrets_content).group(1)
        refresh_token = re.search(r'SPOTIFY_REFRESH_TOKEN\s*=\s*"([^"]+)"', secrets_content).group(1)
        return client_id, client_secret, refresh_token
    except AttributeError:
        print("Error: Failed to parse credentials from secrets.h.")
        print("Make sure SPOTIFY_CLIENT_ID, SPOTIFY_CLIENT_SECRET, and SPOTIFY_REFRESH_TOKEN are defined.")
        sys.exit(1)


def refresh_access_token(client_id, client_secret, refresh_token):
    """Exchanges the refresh token for a temporary access token."""
    print("[Auth] Refreshing Spotify Access Token...")
    token_url = "https://accounts.spotify.com/api/token"
    payload = {
        "grant_type": "refresh_token",
        "refresh_token": refresh_token,
        "client_id": client_id,
        "client_secret": client_secret
    }
    
    response = requests.post(token_url, data=payload)
    if response.status_code != 200:
        print(f"[Auth] Error refreshing token: HTTP {response.status_code}")
        print(response.text)
        sys.exit(1)
        
    return response.json().get("access_token")


def fetch_liked_songs(access_token, max_tracks=1000):
    """Paginates through user's liked tracks to gather up to max_tracks."""
    print(f"[API] Fetching Liked Songs (max: {max_tracks})...")
    headers = {"Authorization": f"Bearer {access_token}"}
    limit = 50
    offset = 0
    tracks = []

    while len(tracks) < max_tracks:
        tracks_url = f"https://api.spotify.com/v1/me/tracks?limit={limit}&offset={offset}"
        response = requests.get(tracks_url, headers=headers)
        
        if response.status_code != 200:
            print(f"[API] Error fetching library: HTTP {response.status_code}")
            print(response.text)
            break
            
        data = response.json()
        items = data.get("items", [])
        if not items:
            break
            
        for item in items:
            track = item.get("track")
            if track:
                tracks.append(track)
                if len(tracks) >= max_tracks:
                    break
                    
        print(f"  -> Fetched {len(tracks)} tracks so far...")
        
        # Check if another page exists
        if not data.get("next"):
            break
            
        offset += limit

    return tracks


def main():
    print("=== Spotify Scraper Initializing ===")
    
    # 1. Parse secrets.h
    client_id, client_secret, refresh_token = parse_secrets()
    
    # 2. Get Access Token
    access_token = refresh_access_token(client_id, client_secret, refresh_token)
    
    # 3. Fetch Tracks
    tracks = fetch_liked_songs(access_token, max_tracks=1000)
    
    if not tracks:
        print("\n[Warning] No liked songs found on this Spotify account.")
        return

    # 4. Save to file
    output_filename = "tracks_to_download.txt"
    with open(output_filename, "w", encoding="utf-8") as f:
        for t in tracks:
            # Extract track details
            name = t.get("name", "Unknown Track")
            artists = ", ".join([a.get("name", "Unknown Artist") for a in t.get("artists", [])])
            spotify_url = t.get("external_urls", {}).get("spotify", "")
            
            if spotify_url:
                # Write only the URL (spotdl takes a text file of URLs)
                f.write(spotify_url + "\n")

    print(f"\n[Success] Scrape completed!")
    print(f" -> Found and wrote {len(tracks)} songs to: {output_filename}")
    print("\nNext Steps to Download into MP3s:")
    print(" 1. Install 'spotdl' on your computer:")
    print("      pip install spotdl")
    print(" 2. Download all the songs by running:")
    print(f"      spotdl {output_filename}")
    print(" 3. The tool will download the audio, convert it to MP3, and tag it with metadata/artwork automatically!")


if __name__ == "__main__":
    main()
