#!/usr/bin/env python3
"""
MP3 to RTTTL Converter
----------------------
Converts a monophonic melody MP3 file into a Nokia-style RTTTL buzzer string
using Fast Fourier Transform (FFT) pitch tracking.

Note:
  This script works best on clean, single-instrument solo melodies (e.g. vocals,
  whistle, solo flute/piano). Complex songs with drums and chords will produce
  chaotic/noisy output due to the monophonic limits of a piezo buzzer.

Prerequisites:
  pip install pydub numpy scipy
"""

import sys
import os
import math

# Ensure required libraries are installed
try:
    from pydub import AudioSegment
    import numpy as np
    from scipy.fftpack import fft
except ImportError:
    print("Error: Missing required libraries.")
    print("Please install them by running: pip install pydub numpy scipy")
    sys.exit(1)


# Mapping of note names to semitones relative to C4 (0)
NOTE_NAMES = ["c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"]

def freq_to_note(freq):
    """Converts a frequency in Hz to a musical note (note_name, octave)."""
    if freq < 20: # Below human hearing
        return "p", 0 # Pause / Rest
        
    # A4 = 440Hz is 9 semitones above C4
    # Formula: 12 * log2(freq / 440) + 57 (MIDI number)
    midi_num = round(12 * math.log2(freq / 440.0) + 69)
    
    # RTTTL standard usually supports Octaves 4 to 7
    octave = (midi_num // 12) - 1
    note_idx = midi_num % 12
    
    if octave < 4 or octave > 7:
        return "p", 0 # Outside standard buzzer range
        
    return NOTE_NAMES[note_idx], octave


def analyze_mp3(file_path, frame_ms=150):
    """Loads an MP3, processes it in chunks, and extracts dominant frequencies."""
    print(f"[Audio] Loading {file_path}...")
    # Load audio and force to Mono and 16000Hz (easier to parse)
    sound = AudioSegment.from_file(file_path).set_frame_rate(16000).set_channels(1)
    sr = sound.frame_rate
    samples = np.array(sound.get_array_of_samples())
    
    # Calculate samples per analysis frame
    frame_size = int((frame_ms / 1000.0) * sr)
    total_samples = len(samples)
    
    print(f"[Analysis] Processing {total_samples} samples in {frame_ms}ms frames...")
    
    notes_sequence = []
    
    for start in range(0, total_samples - frame_size, frame_size):
        chunk = samples[start:start + frame_size]
        
        # Apply Hanning window to prevent spectral leakage
        windowed = chunk * np.hanning(len(chunk))
        
        # Fast Fourier Transform
        fft_data = abs(fft(windowed))
        fft_data = fft_data[0:len(fft_data)//2] # Keep positive frequencies
        
        # Find the peak frequency
        peak_idx = np.argmax(fft_data)
        freq = peak_idx * sr / len(chunk)
        
        # Determine the musical note
        note_name, octave = freq_to_note(freq)
        
        # Filter out noise (very low volume chunks)
        volume = np.sqrt(np.mean(chunk**2))
        if volume < 50: # Threshold for silent / background noise
            note_name, octave = "p", 0
            
        notes_sequence.append((note_name, octave))
        
    return notes_sequence


def compress_notes(notes_sequence, frame_ms):
    """Combines consecutive identical notes and calculates their RTTTL durations."""
    compressed = []
    if not notes_sequence:
        return compressed
        
    current_note = notes_sequence[0]
    count = 1
    
    for note in notes_sequence[1:]:
        if note == current_note:
            count += 1
        else:
            compressed.append((current_note, count))
            current_note = note
            count = 1
    compressed.append((current_note, count))
    
    # Convert frame count to RTTTL duration markers
    # RTTTL durations: 1 (whole), 2 (half), 4 (quarter), 8 (eighth), 16 (sixteenth), 32 (thirty-second)
    # We will assume a standard tempo (BPM = 120)
    # At 120 BPM, a quarter note = 500ms.
    # Therefore, a 16th note = 125ms (which is close to our 150ms frame size).
    
    rtttl_notes = []
    for (note_name, octave), frames in compressed:
        duration_ms = frames * frame_ms
        
        # Map milliseconds to closest RTTTL duration (1, 2, 4, 8, 16, 32)
        # Assuming BPM = 120, whole note = 2000ms
        whole_note_ms = 2000
        
        # Calculate ratio of note length relative to whole note
        ratio = duration_ms / whole_note_ms
        
        if ratio >= 0.75: r_dur = 1   # Whole note
        elif ratio >= 0.37: r_dur = 2  # Half note
        elif ratio >= 0.18: r_dur = 4  # Quarter note
        elif ratio >= 0.09: r_dur = 8  # Eighth note
        elif ratio >= 0.04: r_dur = 16 # Sixteenth note
        else: r_dur = 32              # Thirty-second note
        
        rtttl_notes.append((r_dur, note_name, octave))
        
    return rtttl_notes


def generate_rtttl(song_name, rtttl_notes):
    """Formats the note tuples into a valid RTTTL string."""
    # RTTTL format: "Name:d=4,o=5,b=120:notes..."
    header = f"{song_name}:d=4,o=5,b=120:"
    
    note_strings = []
    for dur, name, octv in rtttl_notes:
        if name == "p":
            note_strings.append(f"{dur}p")
        else:
            # If the octave matches the default (5), we can omit it to save characters
            octave_str = str(octv) if octv != 5 else ""
            note_strings.append(f"{dur}{name}{octave_str}")
            
    return header + ",".join(note_strings)


def main():
    if len(sys.argv) < 2:
        print("Usage: python mp3_to_rtttl.py <path_to_mp3_file> [frame_duration_ms]")
        sys.exit(1)
        
    mp3_path = sys.argv[1]
    frame_ms = int(sys.argv[2]) if len(sys.argv) > 2 else 150
    
    if not os.path.exists(mp3_path):
        print(f"Error: File '{mp3_path}' not found.")
        sys.exit(1)
        
    song_name = os.path.splitext(os.path.basename(mp3_path))[0]
    # Clean up name for RTTTL (alphanumeric only, max 10 chars)
    song_name = re.sub(r'[^a-zA-Z0-9]', '', song_name)[:10]
    
    # 1. Run analysis
    raw_notes = analyze_mp3(mp3_path, frame_ms)
    
    # 2. Compress and calculate durations
    rtttl_notes = compress_notes(raw_notes, frame_ms)
    
    # 3. Format string
    rtttl_string = generate_rtttl(song_name, rtttl_notes)
    
    print("\n" + "="*50)
    print("GENERATED RTTTL STRING:")
    print("="*50)
    print(rtttl_string)
    print("="*50)
    print("\nCopy this string and paste it into TAG_MAPPINGS in 'secrets.h'!")

if __name__ == "__main__":
    import re
    main()
