import os
import sys
import math
import subprocess
import wave
import re
from flask import Flask, request, jsonify, render_template
from mdxnet import separate_vocals_mdx

# Try to import numpy and mido. They will be installed during dependencies setup.
try:
    import numpy as np
    import mido
except ImportError:
    print("Warning: numpy and/or mido libraries not installed yet. Please run pip install.")

app = Flask(__name__)

# Directory setup inside the Flask app root
UPLOAD_FOLDER = os.path.join(app.root_path, 'static', 'uploads')
OUTPUT_FOLDER = os.path.join(app.root_path, 'static', 'output')
os.makedirs(UPLOAD_FOLDER, exist_ok=True)
os.makedirs(OUTPUT_FOLDER, exist_ok=True)

app.config['UPLOAD_FOLDER'] = UPLOAD_FOLDER
app.config['OUTPUT_FOLDER'] = OUTPUT_FOLDER


# ==========================================
# 3. Autocorrelation Pitch Tracker
# ==========================================
def detect_pitch_autocorrelation(signal, sr, min_freq=80, max_freq=1000):
    """
    Finds the fundamental frequency in a chunk of audio using autocorrelation.
    """
    min_period = int(sr / max_freq)
    max_period = int(sr / min_freq)
    
    # Compute Autocorrelation
    r = np.correlate(signal, signal, mode='full')
    r = r[len(r)//2:] # Keep positive lags
    
    if len(r) <= max_period:
        return 0
        
    # Search for the correlation peak in the note frequency period range
    peak_segment = r[min_period:max_period]
    if len(peak_segment) == 0:
        return 0
        
    peak = np.argmax(peak_segment) + min_period
    
    # Ensure correlation is strong enough (avoids tracking silent noise)
    if r[0] > 0:
        val = r[peak] / r[0]
        if val < 0.25: # Threshold
            return 0
            
    return sr / peak


def transcribe_to_midi(wav_path, midi_path, frame_ms=100, step_ms=50):
    """
    Processes the WAV audio in overlapping frames, tracks pitches,
    applies a median filter for smoothing, merges short notes,
    and saves the monophonic melody into a MIDI file.
    """
    with wave.open(wav_path, 'rb') as w:
        params = w.getparams()
        nchannels, sampwidth, framerate, nframes = params[:4]
        frames = w.readframes(nframes)
        
    dtype = np.int16 if sampwidth == 2 else np.int8
    samples = np.frombuffer(frames, dtype=dtype).astype(np.float32) / np.iinfo(dtype).max
    
    frame_size = int((frame_ms / 1000.0) * framerate)
    step_size = int((step_ms / 1000.0) * framerate)
    
    note_events = []
    current_sample = 0
    
    # Step through audio and track pitch in each window
    while current_sample + frame_size < len(samples):
        frame = samples[current_sample:current_sample + frame_size]
        
        # Calculate root-mean-square volume to filter out silent pauses
        volume = np.sqrt(np.mean(frame**2))
        if volume > 0.020: # Slightly higher audio threshold for cleaner outputs
            freq = detect_pitch_autocorrelation(frame, framerate)
            if freq > 0:
                # Convert frequency to MIDI note index
                midi_num = round(12 * math.log2(freq / 440.0) + 69)
                if 40 <= midi_num <= 85: # Keep within comfortable buzzer range (E2 to C#6)
                    time_sec = current_sample / framerate
                    note_events.append((time_sec, midi_num))
                    
        current_sample += step_size
        
    if not note_events:
        return 120, []
        
    # Apply a Median Filter to note numbers to remove transient pitch tracking errors
    smoothed_events = []
    window_size = 5 # 5 frames = 250ms window
    for i in range(len(note_events)):
        start_idx = max(0, i - window_size // 2)
        end_idx = min(len(note_events), i + window_size // 2 + 1)
        neighbors = [note_events[j][1] for j in range(start_idx, end_idx)]
        median_note = int(np.median(neighbors))
        smoothed_events.append((note_events[i][0], median_note))

    # Compress frame notes into continuous notes with start/end times
    bpm = 120
    raw_notes = []
    last_time, last_note = smoothed_events[0]
    duration = step_ms / 1000.0
    
    for time_sec, note_num in smoothed_events[1:]:
        # If it's the same note and close enough in time, extend it
        if note_num == last_note and time_sec <= last_time + duration + 0.02:
            duration += step_ms / 1000.0
        else:
            raw_notes.append((last_time, last_time + duration, last_note))
            last_time = time_sec
            last_note = note_num
            duration = step_ms / 1000.0
    raw_notes.append((last_time, last_time + duration, last_note))
    
    # Merge notes shorter than 150ms into neighboring notes to avoid rapid buzzer clickiness
    processed_notes = []
    for start, end, note in raw_notes:
        dur = end - start
        if dur < 0.15:
            if processed_notes:
                prev_start, prev_end, prev_note = processed_notes[-1]
                processed_notes[-1] = (prev_start, end, prev_note)
            else:
                processed_notes.append((start, end, note))
        else:
            processed_notes.append((start, end, note))
            
    # Monophonic filter: resolve overlapping boundaries and insert rests
    monophonic = []
    last_end = 0.0
    for start, end, note in processed_notes:
        if start >= last_end:
            # If there is a silence gap of > 100ms, add a rest (note=0)
            if start > last_end + 0.10:
                monophonic.append((last_end, start, 0))
            monophonic.append((start, end, note))
            last_end = end
        else:
            # If notes overlap, cut off the previous note
            if monophonic:
                prev = monophonic[-1]
                monophonic[-1] = (prev[0], start, prev[2])
            monophonic.append((start, end, note))
            last_end = end
                
    # Build MIDI file using mido
    mid = mido.MidiFile()
    track = mido.MidiTrack()
    mid.tracks.append(track)
    
    # Set tempo
    tempo = mido.bpm2tempo(bpm)
    track.append(mido.MetaMessage('set_tempo', tempo=tempo, time=0))
    track.append(mido.Message('program_change', program=80, time=0)) # Synthesizer square wave lead
    
    # Write notes as delta ticks
    ticks_per_beat = mid.ticks_per_beat
    ticks_per_sec = ticks_per_beat * (bpm / 60.0)
    
    last_event_ticks = 0
    for start, end, note in monophonic:
        if note == 0:
            continue
            
        start_ticks = int(start * ticks_per_sec)
        end_ticks = int(end * ticks_per_sec)
        
        # Note On
        delta_on = start_ticks - last_event_ticks
        if delta_on < 0: delta_on = 0
        track.append(mido.Message('note_on', note=note, velocity=64, time=delta_on))
        last_event_ticks = start_ticks
        
        # Note Off
        delta_off = end_ticks - last_event_ticks
        if delta_off < 0: delta_off = 0
        track.append(mido.Message('note_off', note=note, velocity=0, time=delta_off))
        last_event_ticks = end_ticks
        
    mid.save(midi_path)
    return bpm, monophonic


# ==========================================
# 4. MIDI to RTTTL Converter Engine
# ==========================================
NOTE_NAMES = ["c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"]

def midi_note_to_rtttl(midi_num):
    octave = (midi_num // 12) - 1
    note_idx = midi_num % 12
    if octave < 4: octave = 4
    elif octave > 7: octave = 7
    return NOTE_NAMES[note_idx], octave


def generate_rtttl_string(bpm, events, song_name):
    # Limit to first 120 notes to keep RTTTL string size reasonable for ESP32/Arduino IDE
    events = events[:120]
    
    if not events:
        return f"{song_name}:d=4,o=5,b={bpm}:4p"
        
    whole_note_sec = 240.0 / bpm
    rtttl_notes = []
    
    for start, end, note_num in events:
        duration = end - start
        ratio = duration / whole_note_sec
        
        # Map durations to closest standard division (1, 2, 4, 8, 16, 32)
        is_dotted = False
        r_dur = 4
        
        divisions = [1, 2, 4, 8, 16, 32]
        best_diff = 999.0
        
        for div in divisions:
            standard_ratio = 1.0 / div
            dotted_ratio = standard_ratio * 1.5
            
            # Check standard duration
            diff = abs(ratio - standard_ratio)
            if diff < best_diff:
                best_diff = diff
                r_dur = div
                is_dotted = False
                
            # Check dotted duration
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
            octave_str = str(octave) if octave != 5 else ""
            rtttl_notes.append(f"{r_dur}{name}{octave_str}{dot_str}")
            
    # Format header
    clean_name = re.sub(r'[^a-zA-Z0-9]', '', song_name)[:10]
    header = f"{clean_name}:d=4,o=5,b={bpm}:"
    return header + ",".join(rtttl_notes)


# ==========================================
# 5. Flask Web Routes
# ==========================================
@app.route('/')
def index():
    return render_template('index.html')


@app.route('/upload', methods=['POST'])
def upload_file():
    if 'file' not in request.files:
        return jsonify({"error": "No file uploaded"}), 400
        
    file = request.files['file']
    if file.filename == '':
        return jsonify({"error": "No file selected"}), 400
        
    if not (file.filename.endswith('.mp3') or file.filename.endswith('.wav')):
        return jsonify({"error": "Only .mp3 and .wav files are supported"}), 400

    # Save original uploaded file
    base_name = os.path.splitext(file.filename)[0]
    safe_name = re.sub(r'[^a-zA-Z0-9_-]', '', base_name)[:30]
    extension = os.path.splitext(file.filename)[1]
    
    orig_filename = f"{safe_name}_original{extension}"
    orig_filepath = os.path.join(UPLOAD_FOLDER, orig_filename)
    file.save(orig_filepath)
    
    # Path settings
    stereo_wav_filename = f"{safe_name}_stereo.wav"
    stereo_wav_path = os.path.join(UPLOAD_FOLDER, stereo_wav_filename)
    
    vocal_wav_filename = f"{safe_name}_vocals.wav"
    vocal_wav_path = os.path.join(OUTPUT_FOLDER, vocal_wav_filename)
    
    midi_filename = f"{safe_name}.mid"
    midi_path = os.path.join(OUTPUT_FOLDER, midi_filename)
    
    try:
        # Step 1. Convert MP3/WAV to standardized stereo 44.1kHz WAV using FFmpeg
        print(f"[Server] Decoding {file.filename} to standardized WAV...")
        cmd = ['ffmpeg', '-y', '-i', orig_filepath, '-ac', '2', '-ar', '44100', stereo_wav_path]
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        
        # Step 2. Apply vocal isolation (MDX-Net Voc_FT ONNX)
        print("[Server] Isolating vocals using MDX-Net...")
        inst_wav_filename = f"{safe_name}_instrumental.wav"
        inst_wav_path = os.path.join(OUTPUT_FOLDER, inst_wav_filename)
        separate_vocals_mdx(stereo_wav_path, vocal_wav_path, inst_wav_path)
        
        # Step 3. Transcribe isolated vocals to MIDI
        print("[Server] Transcribing pitches to MIDI...")
        bpm, events = transcribe_to_midi(vocal_wav_path, midi_path)
        
        # Step 4. Generate RTTTL string
        print("[Server] Generating RTTTL buzzer code...")
        rtttl_str = generate_rtttl_string(bpm, events, safe_name)
        
        # Clean up temporary stereo file to save space
        if os.path.exists(stereo_wav_path):
            os.remove(stereo_wav_path)
            
        return jsonify({
            "success": True,
            "songName": base_name,
            "rtttl": rtttl_str,
            "originalUrl": f"/static/uploads/{orig_filename}",
            "instrumentalUrl": f"/static/output/{inst_wav_filename}",
            "vocalsUrl": f"/static/output/{vocal_wav_filename}",
            "midiUrl": f"/static/output/{midi_filename}"
        })
        
    except subprocess.CalledProcessError:
        return jsonify({"error": "Failed to process audio. Ensure FFmpeg is installed and in the system PATH."}), 500
    except Exception as e:
        return jsonify({"error": str(e)}), 500


if __name__ == '__main__':
    # Run server locally on port 5000
    print("=== Launching local Transcription App ===")
    print("Go to: http://127.0.0.1:5000")
    app.run(host='127.0.0.1', port=5000, debug=True)
