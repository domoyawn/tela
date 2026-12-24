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
`conditioning external text override ...`. Tela's own 4B + PlatoKey pass still produces
the request scaffold (layout, tags, reference VAE latents); its text is then discarded.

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
  the Tela job so the 4B encoder and Tela do not compete for host RAM / VRAM.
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

- RTX 3060 12 GB; Tela `--vram-budget 6gb`; ComfyUI runs the 4B encoder on the same host.
- 480x864, 124 frames (5.17 s), 4-step LoRA, seed 4245, 3 reference images.
- `generate_video_ref` via mcp-comfy completed with `engine=tela`; the output is
  `mcp_tela_480p_4step.mp4` (h264 480x864 124f + AAC 32 kHz stereo).
- Tela render: 76.8 s, peak 5.33 GiB. ASR of the generated audio produced intelligible
  Mandarin instead of the 4B + PlatoKey baseline's English gibberish.
- The CLI `--external-conditioning` result was bit-identical to the earlier
  `--request`-injection result (video and audio latent tensors, and final mp4 sha256).

## Limits

- 720p/768p has not been exercised end to end. The MCP graph now computes conditioning at
  the requested width and height (so no precomputed file is needed), but tag alignment and
  VRAM/RAM peaks for the 8-step 768x1344 preset still need a test. The earlier precomputed
  480p file `[1699,5120]` cannot be injected into a 768p request (`[3550,5120]`).
- `/tmp/tela_external_conditioning_*.safetensors` files are not deleted automatically yet.
- Reverting `clipproj_nodes.patch` restores the previous native tokenization; do it together
  with the mcp-comfy and tela node reverts if a full native fallback is wanted.
