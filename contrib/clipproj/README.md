# External ClipProj text conditioning for Tela H3

This directory records the ComfyUI-side bridge used on the development host to feed a
MiniMax H3 text conditioning computed by ComfyUI's **Qwen3-VL-4B + ClipProj** path into
Tela's H3 renderer. Tela still owns sampling and decoding; only the request's `text`
embedding payload is replaced.

## Engine side

`--external-conditioning <file.safetensors>` (commit `f03909b`, branch
`feature/external-condition-clipproj`) reads

- `conditioning` F32 `[1,N,5120]` or `[N,5120]`
- `minimax_token_tags` I64 `[N]`

validates the shape and tags against the request layout, converts the F32 embeddings to
BF16, and replaces `r.text`. It applies to both prompt/refs and `--request` paths and logs
`conditioning external text override ...`.

In prompt/refs mode the external file now builds Tela's `engine::Prompt` directly
(`request::read_external_prompt`: BF16 states + U8 tags, empty keep). Tela's own
Qwen3-VL-4B + PlatoKey encoder is **not loaded**; its VAE reference encoding and DiT remain.
The prompt cache is forced to miss in this mode so a stale PlatoKey prompt can never be
reused. Unsupported combinations are rejected: context windowing, `--cfg > 1.0`,
`--ref-tokens codec/pcrg`, and `--remake`. The log line is
`external conditioning supplied; Tela text encoder and PlatoKey are not used`.

## ComfyUI / mcp-comfy patches

| Patch | Target |
| :--- | :--- |
| `tela_nodes.patch` | `ComfyUI/custom_nodes/tela-comfyui/tela_nodes.py` |
| `mcp_comfy_server.patch` | `~/mcp-comfy/server.py` |
| `clipproj_nodes.patch` | `ComfyUI/custom_nodes/ComfyUI-ClipProj/clipproj_nodes.py` |

Apply from the directory containing each target, for example:

```bash
patch -p1 -d ~/ComfyUI/custom_nodes/tela-comfyui < tela_nodes.patch
patch -p1 -d ~/mcp-comfy < mcp_comfy_server.patch
patch -p1 -d ~/ComfyUI/custom_nodes/ComfyUI-ClipProj < clipproj_nodes.patch
```

- `tela_nodes.patch` adds the optional `conditioning` (CONDITIONING) and
  `external_conditioning` (path) inputs to `TelaVideoRender`, writes ComfyUI's conditioning
  to a Tela-contract safetensors file, and frees ComfyUI's cached models before submitting
  the Tela job so the 4B encoder and Tela do not compete for host RAM / VRAM. This free step
  is still required: with Tela's auto VRAM budget and its idle host heap of about 21 GB,
  keeping ComfyUI's 7.2 GB Qwen resident left only 3.56 GiB available against Tela's
  3.90 GiB reserve, and the Tela job failed in `read_clip` before rendering.
- `mcp_comfy_server.patch` builds the `CLIPLoader(qwen3vl_4b_int8_convrot) ->
  ClipProjApply(mmh3-4b-ClipProj-v3-mlp) -> MiniMaxH3ReferenceToVideo -> TelaVideoRender`
  graph when `MCP_LOCAL_H3_ENGINE=tela`. The MiniMax node receives the same trimmed prompt
  and reference media as Tela, sends no VAE, and only its text conditioning is connected.
- `clipproj_nodes.patch` registers the seven H3 added tokens (`<d>`, `</d>`, `<|cutoff|>`,
  `<|lyrics_start|>`, `<|lyrics_end|>`, `<|caption_start|>`, `<|caption_end|>`) on the
  4B tokenizer. Without this, the generic Qwen3-VL tokenizer splits `<d>`/`</d>`, and some
  prompts tokenize one token longer than Tela's H3 tokenizer, so the conditioning shape no
  longer matches the Tela layout.

## Verified configuration

- RTX 3060 12 GB; the first runs used Tela `--vram-budget 6gb`, the host now uses
  `--vram-budget auto`; ComfyUI runs the 4B encoder on the same host.
- 480x864, 124 frames (5.17 s), 4-step LoRA, seed 4245, 3 reference images.
- `generate_video_ref` via mcp-comfy completed with `engine=tela`; the output is
  `mcp_tela_480p_4step.mp4` (h264 480x864 124f + AAC 32 kHz stereo).
- Tela render: 76.8 s, peak 5.33 GiB. ASR of the generated audio produced intelligible
  Mandarin instead of the 4B + PlatoKey baseline's English gibberish.
- The CLI `--external-conditioning` result was bit-identical to the earlier
  `--request`-injection result (video and audio latent tensors, and final mp4 sha256).

After the direct-prompt change, with the host's current `--vram-budget auto --start-free
--idle-unload-seconds 60`:

- CLI 480p/4-step/5s: no `text_encoder`/`plato_key` log lines; video/audio latents are
  bit-identical to the earlier request-injection result. Comparing a Tela-own request with
  an external-mode request for the same MCP prompt differs only in the `text` tensor;
  everything else (layout, positions, segments, cond_video, noise, sigmas) is identical.
- MCP `generate_video_ref` jobs completed in 160 s steady (201 s right after a cold service
  start); Tela's render stage was 66.9 s with peak 10.79 GiB VRAM, versus 76.8 s and
  5.33 GiB with the old 6 GB budget and Tela's own Qwen.
- Host residency was measured and rejected: Tela's idle-unload frees VRAM but keeps about
  21 GB host RSS, so ComfyUI Qwen and Tela DiT cannot stay resident on this 31 GB / 12 GB
  machine. `_free_comfy_models()` and the 60 s Tela idle-unload stay in place.

## Limits

- 720p/768p has not been exercised end to end. The MCP graph now computes conditioning at
  the requested width and height (so no precomputed file is needed), but tag alignment and
  VRAM/RAM peaks for the 8-step 768x1344 preset still need a test. The earlier precomputed
  480p file `[1699,5120]` cannot be injected into a 768p request (`[3550,5120]`).
- `/tmp/tela_external_conditioning_*.safetensors` files are not deleted automatically yet.
- Reverting `clipproj_nodes.patch` restores the previous native tokenization; do it together
  with the mcp-comfy and tela node reverts if a full native fallback is wanted.
