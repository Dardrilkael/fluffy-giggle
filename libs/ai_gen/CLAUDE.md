# libs/ai_gen - CLAUDE.md

Headless dense, convolutional, text-embedding and image+text neural networks
with supervised training in C++20. The desktop front end is
`apps/ai_gen_trainer`. World generation is intentionally not part of this
library or its app.

## Scope and dependencies
- Sequential dense networks and a fixed multimodal shape: an optional NCHW
  image encoder (Conv2D, max/average pooling, flatten), an optional learned
  token-embedding encoder with mean pooling, then one shared dense trunk.
  Hybrids concatenate image-then-text; this is not a generic DAG.
- Linear, ReLU, sigmoid and tanh activations; mini-batch SGD/Adam; MSE for
  dense/fixed-image tensors and stable softmax cross-entropy for fixed class
  IDs. Image output is a fixed tensor, not an image codec.
- `ws::core` is PUBLIC for Result/Status. `ws::math` is PRIVATE: its Matrix
  performs runtime-sized batch and im2col multiplication only inside `src/`.
  Never expose a Matrix or third-party type under `include/`.
- No settings, jobs, ui, platform or third-party dependency. JSON/CSV
  conversion belongs to the app; a future GUI composes a session with jobs.
- RNNs, attention, arbitrary text generation, GPU execution, tokenization and
  preprocessing are future work, not hidden partial features.

## Public model/data contract
- `NetworkSpec{input_size, layers}` remains the dense v1 API.
  `MultimodalSpec{image, text, trunk, output}` covers image-only, text-only and
  hybrid models. `Architecture` is their variant; use `Model::spec()`.
  `architecture()` retains its dense-only precondition.
- `Dataset` owns flat row-major floats. `MultimodalInputs` owns explicit rows,
  optional flat NCHW image floats and row-major `uint32_t` token IDs;
  `MultimodalDataset` adds either `uint32_t` class targets or flat NCHW image
  targets. Specs, not vector sizes or CSV maxima, determine all dimensions.
- `Model::create` uses local seeded Glorot/embedding initialization and zero
  biases. Dense, convolution and embedding parameters are independent of the
  separate shuffle RNG stream.
- `predict` / `predict_batch` return owned row-major floats. Class models
  return probabilities and also `predict_classes`; image models return fixed
  flat NCHW tensors. Empty prediction batches are valid; training data must be
  nonempty.
- MSE is `sum(error^2)/(rows*outputs)` with matching delta normalization.
  Cross-entropy averages over rows (not classes), uses max-subtracted
  softmax/log-sum-exp, and has delta `(probabilities-one_hot)/batch_rows`.
  Partial batches use their actual row count.
- Conv weights are `(in_c*kernel_h*kernel_w) x output_channels`; im2col kernel
  order is input channel, kernel y, kernel x. Backward uses col2im scatter-add
  for overlaps and never sends padding gradients to inputs. Max-pool ties pick
  the lowest flat source index; average pooling divides by the full window.
  Repeated token IDs scatter-add into the same embedding row.
- All malformed public inputs and runtime failures return `AiGenError` through
  `ws::core::Result`/`Status`; standard exceptions do not cross the boundary.
  Non-finite samples, options, activations, losses, gradients or parameters
  reject loudly. A numerical failure mid-training can leave earlier updates
  applied; save only after successful training.

## TrainingSession and exact resume
- `TrainingSession::create` owns the model, `TrainingData`, optimizer moments,
  full shuffle order/RNG and cursor. `Model::train` is the compatibility
  wrapper: current weights are retained, but optimizer/shuffle state is fresh.
- `run(additional_epochs, RunOptions)` adds epochs to the saved completed count;
  it never silently resets. Batch limits, a stop predicate and progress
  callbacks operate at committed mini-batch boundaries. `request_stop()` and
  `stop_requested()` are the only calls safe from a control thread; the stop
  latch requires an explicit paused `reset_stop()`.
- Only the training worker mutates model/optimizer/order/progress. Model access,
  `take_model`, model saves and checkpoint saves are paused-only. Progress
  callbacks receive a value snapshot on the training thread.
- A stop is checked before starting another update. The selected forward/
  backward/optimizer update finishes, then batch/optimizer/epoch counters are
  committed together. Reaching the requested target is `completed`; an earlier
  batch-limit/stop exit is a successful `stopped` report.
- Checkpoints persist architecture and every dense/conv/embedding parameter,
  optimizer kind/hyperparameters and every Adam moment, timestep, batch size,
  shuffle flag/seed, complete `mt19937_64` state, complete current row order,
  epoch/batch/cumulative counters, last loss and dataset fingerprint.
- A mid-epoch resume reuses the saved order before advancing RNG. At an epoch
  boundary the previous order is retained too: the next epoch shuffles that
  permutation, not a reconstructed identity order. This is required for
  bitwise-exact resume.
- Dataset identity is SHA-256 over canonical architecture dimensions, row and
  modality/target widths, IEEE-754 float bits and fixed-width token/class IDs
  in sample order. Pathnames and CSV spelling are irrelevant; changed content,
  dimensions or sample order are rejected before mutation. The dataset itself
  is not embedded.
- `inspect_checkpoint` returns validated architecture/options/progress,
  parameter count and dataset identity without requiring data. It lets tools
  parse the correctly typed CSV before `load_checkpoint` verifies its identity.

## Model and checkpoint files
- Dense WSAIGEN v1 remains loadable and byte-stable. Multimodal inference uses
  WSAIGEN v2 with explicit modality, operation, shape, activation, output and
  parameter records. Inference stores no optimizer state, seeds,
  hyperparameters or normalization.
- Checkpoint v1 uses distinct `WSAICKPT` magic, a checked payload length and
  SHA-256 payload digest. It includes the model payload and exact-resume state.
  Model load rejects checkpoint magic and checkpoint load rejects inference
  magic. Model/checkpoint reads are capped at 256 MiB/1 GiB respectively.
- Encodings are little-endian with IEEE-754 binary32 values. Counts, shapes,
  permutations, optimizer layouts/cursors, RNG state, truncation, trailing
  bytes, non-finite parameters/moments and checksums are validated.
- Inference/checkpoint writes use a uniquely created sibling temporary,
  checked write/flush/close and `MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH)`
  on Windows or atomic POSIX rename. Repeated replacement is supported.
  Readers see old-complete/new-complete, not partial files; parent-directory
  syncing and power-loss durability are not promised.

## Tests
```
ctest --preset debug -R ai_gen
```
The suite preserves dense forward/optimizer/XOR/v1 regressions and adds SHA-256
vectors, central finite differences over every conv/embedding/trunk parameter,
pool routing/ties, text probabilities/class IDs, multimodal validation, v2
round trips, and bitwise-exact dense/image/text SGD/Adam plus hybrid Adam
stop-save-load-resume at mid-epoch and epoch boundaries. Same-process
continuation, final-batch limits, metadata/framing validation and Windows
failed-replacement preservation are covered too. The separate
`ai_gen_trainer_smoke` exercises real JSON/CSV CNN/text/hybrid/image-output
commands, malformed input, exact resume and an actual console interrupt
followed by resume.
