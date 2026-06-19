import os
import sys
import wave
import urllib.request
import numpy as np
import torch
import onnxruntime as ort

MODEL_URL = "https://github.com/TRvlvr/model_repo/releases/download/all_public_uvr_models/UVR-MDX-NET-Voc_FT.onnx"
MODELS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "models")
MODEL_PATH = os.path.join(MODELS_DIR, "UVR-MDX-NET-Voc_FT.onnx")

class MDXModel:
    def __init__(self, device):
        self.device = device
        self.dim_f = 3072
        self.dim_t = 256
        self.dim_c = 4
        self.n_fft = 7680
        self.hop = 1024
        self.compensation = 1.043
        
        self.n_bins = self.n_fft // 2 + 1
        self.chunk_size = self.hop * (self.dim_t - 1)
        self.window = torch.hann_window(window_length=self.n_fft, periodic=True).to(device)
        
        self.freq_pad = torch.zeros([1, self.dim_c, self.n_bins - self.dim_f, self.dim_t]).to(device)

    def stft(self, x):
        x = x.reshape([-1, self.chunk_size])
        x = torch.stft(
            x,
            n_fft=self.n_fft,
            hop_length=self.hop,
            window=self.window,
            center=True,
            return_complex=True,
        )
        x = torch.view_as_real(x)
        x = x.permute([0, 3, 1, 2])
        x = x.reshape([-1, 2, 2, self.n_bins, self.dim_t]).reshape([-1, 4, self.n_bins, self.dim_t])
        return x[:, :, :self.dim_f]

    def istft(self, x):
        freq_pad = self.freq_pad.repeat([x.shape[0], 1, 1, 1])
        x = torch.cat([x, freq_pad], -2)
        x = x.reshape([-1, 2, 2, self.n_bins, self.dim_t]).reshape([-1, 2, self.n_bins, self.dim_t])
        x = x.permute([0, 2, 3, 1])
        x = x.contiguous()
        x = torch.view_as_complex(x)
        x = torch.istft(
            x,
            n_fft=self.n_fft,
            hop_length=self.hop,
            window=self.window,
            center=True,
        )
        return x.reshape([-1, 2, self.chunk_size])

def download_model():
    os.makedirs(MODELS_DIR, exist_ok=True)
    if not os.path.exists(MODEL_PATH):
        print(f"[MDX-Net] Downloading vocal isolation model from {MODEL_URL}...")
        print("[MDX-Net] This is a one-time download (~60MB)...")
        
        def progress(block_num, block_size, total_size):
            percent = int(block_num * block_size * 100 / total_size)
            if percent > 100: percent = 100
            sys.stdout.write(f"\r[MDX-Net] Downloading: {percent}%")
            sys.stdout.flush()
            
        urllib.request.urlretrieve(MODEL_URL, MODEL_PATH, progress)
        print("\n[MDX-Net] Download complete!")
    else:
        print("[MDX-Net] Model file already cached.")

def separate_vocals_mdx(input_wav_path, output_vocals_path, output_inst_path):
    download_model()
    
    device = torch.device("cuda:0" if torch.cuda.is_available() else "cpu")
    providers = ["CUDAExecutionProvider", "CPUExecutionProvider"] if torch.cuda.is_available() else ["CPUExecutionProvider"]
    
    print(f"[MDX-Net] Using Device: {device}")
    
    model = MDXModel(device)
    ort_session = ort.InferenceSession(MODEL_PATH, providers=providers)
    
    # Warm up session
    ort_session.run(None, {"input": np.random.randn(1, 4, model.dim_f, model.dim_t).astype(np.float32)})
    
    # Read input WAV
    with wave.open(input_wav_path, 'rb') as w:
        params = w.getparams()
        nchannels, sampwidth, framerate, nframes = params[:4]
        if nchannels != 2:
            raise ValueError("Input WAV must be stereo 44.1kHz")
        if framerate != 44100:
            raise ValueError(f"Input WAV must be 44100Hz, got {framerate}Hz")
        frames = w.readframes(nframes)
        
    dtype = np.int16 if sampwidth == 2 else np.int8
    data = np.frombuffer(frames, dtype=dtype)
    wave_data = data.reshape(-1, 2).T.astype(np.float32) / np.iinfo(dtype).max
    
    # Pad wave
    n_sample = wave_data.shape[1]
    trim = model.n_fft // 2
    gen_size = model.chunk_size - 2 * trim
    pad = gen_size - n_sample % gen_size
    
    wave_padded = np.concatenate(
        (
            np.zeros((2, trim)),
            wave_data,
            np.zeros((2, pad)),
            np.zeros((2, trim)),
        ),
        axis=1,
    )
    
    mix_waves = []
    for i in range(0, n_sample + pad, gen_size):
        chunks = wave_padded[:, i : i + model.chunk_size]
        mix_waves.append(chunks)
        
    mix_waves = torch.tensor(np.array(mix_waves), dtype=torch.float32).to(device)
    
    print("[MDX-Net] Separating audio stems...")
    processed_chunks = []
    for chunk in mix_waves:
        spec = model.stft(chunk)
        
        onnx_inputs = {"input": spec.cpu().numpy()}
        onnx_outputs = ort_session.run(None, onnx_inputs)[0]
        
        spec_out = torch.tensor(onnx_outputs).to(device)
        wav_out = model.istft(spec_out)
        
        wav_trimmed = wav_out[:, :, trim:-trim].transpose(0, 1).reshape(2, -1).cpu().numpy()
        processed_chunks.append(wav_trimmed)
        
    # Reconstruct whole track
    vocals = np.concatenate(processed_chunks, axis=-1)[:, :-pad]
    vocals = np.clip(vocals, -1.0, 1.0)
    vocals_int = (vocals * np.iinfo(dtype).max).astype(dtype)
    
    # Difference (Instrumental)
    instrumental = (-vocals * model.compensation) + wave_data
    instrumental = np.clip(instrumental, -1.0, 1.0)
    instrumental_int = (instrumental * np.iinfo(dtype).max).astype(dtype)
    
    # Save output stems
    with wave.open(output_vocals_path, 'wb') as w_out:
        w_out.setnchannels(1) # mono for transcription
        w_out.setsampwidth(sampwidth)
        w_out.setframerate(framerate)
        # Convert stereo to mono
        vocal_mono = vocals_int.mean(axis=0).astype(dtype)
        w_out.writeframes(vocal_mono.tobytes())
        
    with wave.open(output_inst_path, 'wb') as w_out:
        w_out.setnchannels(2) # stereo for user listening
        w_out.setsampwidth(sampwidth)
        w_out.setframerate(framerate)
        w_out.writeframes(instrumental_int.T.tobytes())
        
    print("[MDX-Net] Separation completed successfully!")
