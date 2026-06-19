#!/usr/bin/env python3
"""
MIDI to RTTTL Converter
----------------------
Parses a MIDI file (.mid) and outputs a Nokia-style RTTTL buzzer string.
Extracts the main melody notes, maps them to buzzer frequencies, and
handles note durations based on the MIDI tempo.

Prerequisites:
  pip install mido
"""

import sys
import os
import re

# Ensure mido is installed
try:
    import mido
except ImportError:
    print("Error: The 'mido' library is not installed.")
    print("Please install it by running: pip install mido")
    sys.exit(1)


# Mapping of MIDI note numbers to RTTTL note names (excluding octave)
NOTE_NAMES = ["c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"]

def midi_note_to_rtttl(midi_num):
    """Converts a MIDI note number (0-127) to an RTTTL note and octave."""
    # MIDI key 60 is C4. MIDI key 69 is A4.
    octave = (midi_num // 12) - 1
    note_idx = midi_num % 12
    
    # RTTTL standard usually supports Octaves 4 to 7
    if octave < 4:
        octave = 4
    elif octave > 7:
        octave = 7
        
    return NOTE_NAMES[note_idx], octave


def parse_midi_file(midi_path):
    """Parses a MIDI file and extracts sequential note events (start_time, end_time, note_num)."""
    print(f"[MIDI] Reading: {midi_path}")
    mid = mido.MidiFile(midi_path)
    
    # 1. Fetch the BPM tempo from the meta messages
    bpm = 120 # Default fallback
    for track in mid.tracks:
        for msg in track:
            if msg.is_meta and msg.type == 'set_tempo':
                bpm = round(mido.tempo2bpm(msg.tempo))
                print(f"[MIDI] Detected Tempo: {bpm} BPM")
                break
                
    # 2. Collect note-on and note-off events with absolute times (in seconds)
    current_time = 0.0
    active_notes = {} # maps note_number -> start_time
    note_events = []  # list of (start_time, end_time, note_number)
    
    # mido.MidiFile implements a generator that merges tracks chronologically,
    # converting delta times to absolute time in seconds automatically.
    for msg in mid:
        current_time += msg.time
        if msg.type == 'note_on' and msg.velocity > 0:
            active_notes[msg.note] = current_time
        elif msg.type == 'note_off' or (msg.type == 'note_on' and msg.velocity == 0):
            if msg.note in active_notes:
                start_time = active_notes[msg.note]
                end_time = current_time
                note_events.append((start_time, end_time, msg.note))
                del active_notes[msg.note]
                
    if not note_events:
        print("Error: No note events found in the MIDI file.")
        sys.exit(1)
        
    # Sort note events by start time
    note_events.sort(key=lambda x: x[0])
    print(f"[MIDI] Found {len(note_events)} note events.")
    
    # 3. Monophonic filter (piezo buzzer can only play one note at a time)
    # If multiple notes overlap, we prioritize the highest pitch note (usually the melody).
    monophonic_events = []
    last_end = 0.0
    
    for start, end, note_num in note_events:
        # Ignore extremely short glitches (less than 10ms)
        if end - start < 0.01:
            continue
            
        if start >= last_end:
            # If there is a noticeable gap between notes, add a rest/pause
            if start > last_end + 0.03: # Gap greater than 30ms
                monophonic_events.append((last_end, start, 0)) # 0 represents a rest (p)
            monophonic_events.append((start, end, note_num))
            last_end = end
        else:
            # Overlap/Chord detected! 
            # If the new note has a higher pitch, truncate the previous note and play this one.
            if note_num > monophonic_events[-1][2] and start > monophonic_events[-1][0]:
                # Adjust end time of the previous note to stop where this one starts
                prev_event = monophonic_events[-1]
                monophonic_events[-1] = (prev_event[0], start, prev_event[2])
                monophonic_events.append((start, end, note_num))
                last_end = end
            else:
                # Otherwise, ignore the overlapping lower note
                continue
                
    return bpm, monophonic_events


def convert_events_to_rtttl(bpm, events, song_name):
    """Converts monophonic events into a standard RTTTL string."""
    # BPM = beats (quarter notes) per minute. 
    # Duration of a whole note in seconds = 240 / BPM.
    whole_note_sec = 240.0 / bpm
    
    rtttl_notes = []
    for start, end, note_num in events:
        duration = end - start
        ratio = duration / whole_note_sec
        
        # Map ratio to standard RTTTL note divisions (1, 2, 4, 8, 16, 32)
        # and check if we should add a dot (which increases duration by 50%)
        is_dotted = False
        r_dur = 4 # Default to quarter note
        
        # Find the best fitting RTTTL division
        divisions = [1, 2, 4, 8, 16, 32]
        best_diff = 999.0
        
        for div in divisions:
            standard_ratio = 1.0 / div
            dotted_ratio = standard_ratio * 1.5
            
            # Compare standard
            diff = abs(ratio - standard_ratio)
            if diff < best_diff:
                best_diff = diff
                r_dur = div
                is_dotted = False
                
            # Compare dotted
            diff_dotted = abs(ratio - dotted_ratio)
            if diff_dotted < best_diff:
                best_diff = diff_dotted
                r_dur = div
                is_dotted = True
                
        dot_str = "." if is_dotted else ""
        
        if note_num == 0:
            rtttl_notes.append(f"{r_dur}p{dot_str}")
        else:
            name, octave = midi_note_to_rtttl(note_num)
            # Omit octave specifier if it matches the default octave (5) to save characters
            octave_str = str(octave) if octave != 5 else ""
            rtttl_notes.append(f"{r_dur}{name}{octave_str}{dot_str}")
            
    # Clean up song name for RTTTL (alphanumeric only, max 10 chars)
    song_name = re.sub(r'[^a-zA-Z0-9]', '', song_name)[:10]
    
    # Header format: "Name:d=default_duration,o=default_octave,b=bpm:notes..."
    header = f"{song_name}:d=4,o=5,b={bpm}:"
    
    # Combine notes
    return header + ",".join(rtttl_notes)


def main():
    if len(sys.argv) < 2:
        print("Usage: python midi_to_rtttl.py <path_to_midi_file>")
        sys.exit(1)
        
    midi_path = sys.argv[1]
    
    if not os.path.exists(midi_path):
        print(f"Error: File '{midi_path}' not found.")
        sys.exit(1)
        
    song_name = os.path.splitext(os.path.basename(midi_path))[0]
    
    # 1. Parse MIDI file to monophonic note sequence
    bpm, events = parse_midi_file(midi_path)
    
    # 2. Convert note events to RTTTL format
    rtttl_string = convert_events_to_rtttl(bpm, events, song_name)
    
    print("\n" + "="*50)
    print("CONVERTED RTTTL STRING:")
    print("="*50)
    print(rtttl_string)
    print("="*50)
    print("\nCopy this string and paste it into TAG_MAPPINGS in 'secrets.h'!")


if __name__ == "__main__":
    main()
