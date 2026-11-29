# ai_gen_trainer

Desktop CLI for `ws::ai_gen`: dense, convolutional, text-embedding and genuinely
branched image+text networks. It trains new weights, saves inference models and
complete resumable checkpoints, inspects architecture/progress, and runs
inference. It does not generate worlds or terrain.

## Dense training (compatible with v1)

```sh
ai_gen_trainer train \
  --data xor.csv --model xor.aigen \
  --layers 2,4,1 --activations tanh,sigmoid \
  --optimizer adam --learning-rate 0.03 --epochs 2000 \
  --batch-size 4 --seed 7
```

`--layers` includes input and output widths. `--activations` supplies one of
`linear`, `relu`, `sigmoid`, `tanh` for every non-input layer. Defaults are
Adam, learning rate 0.001, 100 epochs, batch size 32, seed 0 and shuffling.
`--optimizer sgd` selects SGD; `--no-shuffle` preserves dataset order.

Dense training CSV is headerless: every row has `input_count` input columns
followed by `output_count` floating-point target columns. For example:

```csv
0,0,0
0,1,1
1,0,1
1,1,0
```

## JSON architectures

Use `--architecture FILE.json` instead of `--layers`/`--activations` for an
image-only, text-only or hybrid model. Ready-to-edit examples are in
[`examples/`](examples/):

```sh
ai_gen_trainer train \
  --architecture examples/hybrid_classifier.json \
  --data hybrid.csv --model hybrid.aigen \
  --epochs 100 --batch-size 8 --learning-rate 0.001 --seed 7
```

The root object has required `trunk` and `output` fields and at least one of
`image` or `text`:

- `image.input` is `[channels,height,width]`. Image tensors are flat NCHW.
- `image.layers` is an ordered array of `conv2d`, `max_pool` and `average_pool`
  operations. Conv requires `output_channels`, `kernel:[h,w]` and `activation`;
  `stride:[h,w]` defaults to `[1,1]` and `padding:[h,w]` to `[0,0]`. Pools
  require `kernel`; an omitted stride means the kernel dimensions. Pooling has
  no padding.
- `text` requires `vocabulary_size`, `sequence_length` and `embedding_size`.
  Every sample has exactly `sequence_length` integer token IDs. Learned
  embeddings are mean-pooled.
- `trunk` is an ordered array of `{"units":N,"activation":NAME}` objects,
  including the output layer. In a hybrid, the flattened image encoding and
  mean-pooled text encoding are concatenated in image-then-text order.
- `output` is `{"type":"class","classes":N}` for stable softmax
  cross-entropy, or `{"type":"image","shape":[C,H,W]}` for fixed-size NCHW
  tensor regression with MSE. The final trunk width must equal the class count
  or image volume. Class outputs use linear final-layer logits.

JSON dimensions must be integers, not `2.0`. Unknown, duplicate, missing and
incompatible fields are rejected. Modality sizes, vocabulary and output shapes
are model metadata, never inferred from CSV maxima.

### Multimodal CSV layout

Columns are fixed by the architecture, in this order:

1. `C*H*W` floating-point image inputs, if an image branch exists;
2. `sequence_length` integer token IDs, if a text branch exists;
3. for training only, one integer class ID **or** `C*H*W` floating-point image
   targets, according to `output`.

Prediction CSV contains only columns 1 and 2. A text-classifier training row
for the example above therefore looks like `12,7,90,7,2`; a hybrid row starts
with all image values, then its four token IDs, then its class ID. Image-output
prediction and target values are flat NCHW tensors. There is no tokenizer,
padding mask, header mapping or image-file decoding.

CSV accepts LF and CRLF. Headers, quoting, blank lines, whitespace-padded or
non-finite numbers, fractional/out-of-range IDs, empty files and wrong column
counts are rejected with line/column diagnostics.

## Pause, inspect and resume

Every successful completed or gracefully stopped train/resume writes both:

- the inference model at `--model`;
- a complete checkpoint at `--checkpoint`, defaulting to the model path with
  its extension replaced by `.aigenckpt`.

The checkpoint is written first; success is reported only after replacement
succeeds. It contains architecture, weights, SGD/Adam state and timestep,
hyperparameters, RNG state, complete shuffled row order, epoch/batch cursor and
a SHA-256 dataset identity. The dataset itself is not embedded.

Pause deterministically at a mini-batch boundary:

```sh
ai_gen_trainer train --architecture cnn.json --data train.csv \
  --model run.aigen --epochs 20 --stop-after-batches 10

ai_gen_trainer predict --model run.aigen --data validation.csv

ai_gen_trainer resume --checkpoint run.aigenckpt --data train.csv \
  --model run.aigen --epochs 5
```

`resume --epochs N` means **N additional epochs from the saved completed-epoch
count**, not an absolute target and not a reset. Architecture and optimizer
settings come from the checkpoint. The CSV must contain identical samples in
the same order; changed data is rejected before training resumes.

The first Ctrl+C (or Ctrl+Break on Windows) requests a stop before the next
mini-batch. The current update finishes, the checkpoint and paused inference
model are saved, and the CLI prints progress plus a resume command. The exit
code is 3. A second interrupt uses default termination and can forfeit that
save. `--stop-after-batches` instead exits 0 after saving. Run `reset_stop()`
on a paused C++ session before reusing it after `request_stop()`.

Checkpoint replacement uses a unique sibling temporary, checked write/flush/
close and an atomic OS replace. Readers see the old complete file or the new
complete file, never a partially written payload. This is not a power-loss
durability guarantee: parent-directory syncing is not included.

## Inspect and predict

```sh
ai_gen_trainer info --model hybrid.aigen
ai_gen_trainer info --checkpoint run.aigenckpt
ai_gen_trainer predict --model hybrid.aigen --data inputs.csv
ai_gen_trainer predict --model text.aigen --data tokens.csv --probabilities
ai_gen_trainer predict --model image.aigen --data inputs.csv --output tensors.csv
```

`info --model` prints every modality, ordered image/trunk operation, output
shape, parameter count and loss. `info --checkpoint` additionally prints
optimizer settings, exact cursor/progress and the dataset SHA-256.

Class prediction prints one class/token ID per row by default;
`--probabilities` prints one probability per class instead. Dense and image
outputs print floating-point values with nine significant decimal digits to
round-trip IEEE-754 binary32. Output defaults to stdout (`--output -`).

`--help` prints usage. Exit 0 is success, 1 is a data/model/training/I/O
failure, 2 is a command-line usage error, and 3 is a graceful console-interrupt
stop after both files were saved.

## File formats and non-goals

Dense inference files remain byte-compatible with WSAIGEN v1. Multimodal
inference files use WSAIGEN v2. Inference files contain architecture and
parameters only, not optimizer moments, hyperparameters or data normalization.
Checkpoints use the distinct `WSAICKPT` magic and are not accepted by
`Model::load`.

This phase does not provide arbitrary text generation, RNNs, attention, GPU
execution, GUI code, image-file codecs, automatic normalization or world
generation. A future GUI can run `TrainingSession` on a worker, request its
atomic stop flag, and inspect/save the model only after the run returns.
