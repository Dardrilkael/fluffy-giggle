#!/usr/bin/env python3
"""End-to-end smoke for the real ai_gen_trainer executable."""

import argparse
import json
import os
import pathlib
import re
import signal
import subprocess
import tempfile


def run(trainer, *args):
    return subprocess.run(
        [str(trainer), *map(str, args)],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def successful(result):
    require(result.returncode == 0, result.stderr + result.stdout)
    return result


def architecture(trunk_units=2, image=False, text=False, image_output=False):
    spec = {
        "trunk": [
            {"units": 4, "activation": "tanh"},
            {"units": trunk_units, "activation": "linear"},
        ],
        "output": ({"type": "image", "shape": [1, 1, trunk_units]}
                   if image_output else {"type": "class", "classes": trunk_units}),
    }
    if image:
        spec["image"] = {
            "input": [1, 2, 2],
            "layers": [{
                "type": "conv2d", "output_channels": 2, "kernel": [2, 2],
                "activation": "tanh",
            }],
        }
    if text:
        spec["text"] = {
            "vocabulary_size": 5, "sequence_length": 2, "embedding_size": 3,
        }
    return spec


def train_json(trainer, root, name, spec, csv, epochs=20, extra=()):
    path = root / f"{name}.json"
    model = root / f"{name}.aigen"
    path.write_text(json.dumps(spec), encoding="utf-8")
    data = root / f"{name}.csv"
    data.write_text(csv, encoding="ascii")
    result = run(
        trainer, "train", "--architecture", path, "--data", data,
        "--model", model, "--epochs", epochs, "--batch-size", 2,
        "--learning-rate", "0.03", "--seed", 19, *extra,
    )
    successful(result)
    return model, data, result


def real_interrupt(trainer, root):
    data = root / "interrupt.csv"
    data.write_text("".join(f"{i % 2},{(i // 2) % 2},{i % 2}\n"
                            for i in range(64)), encoding="ascii")
    model = root / "interrupt.aigen"
    checkpoint = root / "interrupt.aigenckpt"
    command = [
        str(trainer), "train", "--data", str(data), "--model", str(model),
        "--layers", "2,32,1", "--activations", "tanh,linear",
        "--epochs", "1000000", "--batch-size", "4", "--seed", "7",
    ]
    kwargs = {}
    if os.name == "nt":
        kwargs["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP
    else:
        kwargs["start_new_session"] = True
    process = subprocess.Popen(
        command, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, **kwargs)
    try:
        prefix = ""
        while True:
            line = process.stdout.readline()
            require(line != "", "trainer exited before installing its interrupt handler")
            prefix += line
            if line.strip() == "training_started":
                break
        # Python's synthetic CTRL_C_EVENT is ignored by some Windows console
        # configurations; Ctrl+Break exercises the same native graceful handler.
        process.send_signal(signal.CTRL_BREAK_EVENT if os.name == "nt" else signal.SIGINT)
        remaining, errors = process.communicate(timeout=60)
        output = prefix + remaining
        require(process.returncode == 3,
                f"interrupt exit {process.returncode}: {errors}{output}")
        require("status: stopped" in output, output)
        require(model.is_file() and checkpoint.is_file(),
                f"interrupt did not save both files: {output}")
        resumed = run(trainer, "resume", "--checkpoint", checkpoint,
                      "--data", data, "--model", model, "--epochs", 2)
        successful(resumed)
        require("status: completed" in resumed.stdout, resumed.stdout)
        require("completed_epochs: 2" in resumed.stdout, resumed.stdout)
    finally:
        if process.poll() is None:
            process.kill()
            process.communicate()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--trainer", required=True, type=pathlib.Path)
    parser.add_argument("--skip-interrupt", action="store_true")
    args = parser.parse_args()
    trainer = args.trainer.resolve()
    require(trainer.is_file(), f"trainer does not exist: {trainer}")

    with tempfile.TemporaryDirectory(prefix="ws_ai_gen_smoke_") as directory:
        root = pathlib.Path(directory)
        training = root / "xor.csv"
        training.write_bytes(b"0,0,0\r\n0,1,1\r\n1,0,1\r\n1,1,0\r\n")
        model = root / "xor.aigen"
        trained = run(
            trainer,
            "train", "--data", training, "--model", model,
            "--layers", "2,4,1", "--activations", "tanh,sigmoid",
            "--optimizer", "adam", "--learning-rate", "0.03",
            "--epochs", "2000", "--batch-size", "4", "--seed", "7",
        )
        successful(trained)
        require(model.is_file(), "training did not save a model")
        match = re.search(r"^final_mse: ([0-9.eE+-]+)$", trained.stdout, re.MULTILINE)
        require(match is not None, f"missing final_mse: {trained.stdout}")
        require(float(match.group(1)) < 0.02, trained.stdout)
        require((root / "xor.aigenckpt").is_file(), "default checkpoint was not saved")

        info = successful(run(trainer, "info", "--model", model))
        require("inputs: 2\n" in info.stdout, info.stdout)
        require("parameters: 17\n" in info.stdout, info.stdout)
        require("layer 1: units=4 activation=tanh\n" in info.stdout, info.stdout)
        require("layer 2: units=1 activation=sigmoid\n" in info.stdout, info.stdout)

        inputs_lf = root / "inputs_lf.csv"
        inputs_crlf = root / "inputs_crlf.csv"
        inputs_lf.write_bytes(b"0,0\n0,1\n1,0\n1,1\n")
        inputs_crlf.write_bytes(b"1,1\r\n1,0\r\n0,1\r\n0,0\r\n")
        output_file = root / "predictions.csv"
        first = successful(run(trainer, "predict", "--model", model, "--data", inputs_lf))
        second = successful(run(
            trainer, "predict", "--model", model, "--data", inputs_crlf,
            "--output", output_file,
        ))
        require(output_file.is_file(), "prediction output file was not created")
        predictions = [float(line) for line in first.stdout.splitlines()]
        require(len(predictions) == 4, first.stdout)
        require(all(abs(value - target) < 0.2
                    for value, target in zip(predictions, [0.0, 1.0, 1.0, 0.0])),
                first.stdout)
        file_predictions = [float(line) for line in
                            output_file.read_text(encoding="ascii").splitlines()]
        require(file_predictions == predictions[::-1], (first.stdout, second.stdout))

        malformed = root / "malformed.csv"
        for payload, line in [(b"x,y\n", 1), (b"0,0\n\n", 2), (b"0,0,0\n", 1)]:
            malformed.write_bytes(payload)
            failed = run(trainer, "predict", "--model", model, "--data", malformed)
            require(failed.returncode == 1, (failed.returncode, failed.stderr))
            require(f":{line}:" in failed.stderr, failed.stderr)
        malformed.write_bytes(b"nan,0\n")
        failed = run(trainer, "predict", "--model", model, "--data", malformed)
        require(failed.returncode == 1 and ":1:" in failed.stderr, failed.stderr)

        # A mid-epoch dense pause/resume must reproduce uninterrupted bytes.
        dense_data = root / "resume.csv"
        dense_data.write_text("0,0,0\n0,1,1\n1,0,1\n1,1,0\n0.5,0.5,0.5\n",
                              encoding="ascii")
        dense_common = ["--data", dense_data, "--layers", "2,3,1",
                        "--activations", "tanh,linear", "--epochs", 4,
                        "--batch-size", 2, "--learning-rate", "0.01", "--seed", 11]
        full_model = root / "resume-full.aigen"
        successful(run(trainer, "train", "--model", full_model, *dense_common))
        paused_model = root / "resume-paused.aigen"
        paused = successful(run(trainer, "train", "--model", paused_model,
                                *dense_common, "--stop-after-batches", 1))
        require("status: stopped" in paused.stdout, paused.stdout)
        successful(run(trainer, "resume", "--checkpoint", root / "resume-paused.aigenckpt",
                       "--data", dense_data, "--model", paused_model, "--epochs", 4))
        require(full_model.read_bytes() == paused_model.read_bytes(),
                "dense resumed model bytes differ\n" +
                successful(run(trainer, "info", "--checkpoint",
                               root / "resume-full.aigenckpt")).stdout +
                successful(run(trainer, "info", "--checkpoint",
                               root / "resume-paused.aigenckpt")).stdout)
        require((root / "resume-full.aigenckpt").read_bytes() ==
                (root / "resume-paused.aigenckpt").read_bytes(),
                "dense resumed checkpoint bytes differ")

        images = "0,0,0,0,0\n1,1,1,1,1\n0,1,0,1,0\n1,0,1,0,1\n"
        cnn_model, _, cnn_result = train_json(
            trainer, root, "cnn", architecture(image=True), images, epochs=30)
        require("final_loss" in cnn_result.stdout, cnn_result.stdout)
        cnn_info = successful(run(trainer, "info", "--model", cnn_model))
        require("image_input: 1,2,2" in cnn_info.stdout, cnn_info.stdout)
        require("conv2d output_channels=2" in cnn_info.stdout, cnn_info.stdout)
        require("loss: cross_entropy" in cnn_info.stdout, cnn_info.stdout)
        cnn_input = root / "cnn-input.csv"
        cnn_input.write_text("0,0,0,0\n1,1,1,1\n", encoding="ascii")
        cnn_classes = successful(run(trainer, "predict", "--model", cnn_model,
                                     "--data", cnn_input))
        require(all(line in ("0", "1") for line in cnn_classes.stdout.splitlines()),
                cnn_classes.stdout)
        probabilities = successful(run(trainer, "predict", "--model", cnn_model,
                                       "--data", cnn_input, "--probabilities"))
        require(all(len(line.split(",")) == 2 for line in probabilities.stdout.splitlines()),
                probabilities.stdout)

        text_csv = "0,0,0\n1,1,1\n0,1,0\n1,0,1\n"
        text_model, _, text_result = train_json(
            trainer, root, "text", architecture(text=True), text_csv, epochs=100)
        initial = float(re.search(r"^initial_loss: (.+)$", text_result.stdout,
                                  re.MULTILINE).group(1))
        final = float(re.search(r"^final_loss: (.+)$", text_result.stdout,
                                re.MULTILINE).group(1))
        require(final < initial, text_result.stdout)
        text_input = root / "text-input.csv"
        text_input.write_text("0,0\n1,1\n", encoding="ascii")
        successful(run(trainer, "predict", "--model", text_model, "--data", text_input))
        bad_tokens = root / "bad-tokens.csv"
        for payload in ("0.0,1\n", "0,5\n", "0,1,2\n"):
            bad_tokens.write_text(payload, encoding="ascii")
            failed = run(trainer, "predict", "--model", text_model, "--data", bad_tokens)
            require(failed.returncode == 1 and ":1:" in failed.stderr, failed.stderr)

        hybrid_csv = "0,0,0,0,0,1,0\n1,1,1,1,1,0,1\n0,1,0,1,0,0,0\n1,0,1,0,1,1,1\n"
        hybrid_spec = architecture(image=True, text=True)
        hybrid_model, hybrid_data, _ = train_json(
            trainer, root, "hybrid", hybrid_spec, hybrid_csv, epochs=30)
        hybrid_info = successful(run(trainer, "info", "--model", hybrid_model))
        require("image_input:" in hybrid_info.stdout and "text_input:" in hybrid_info.stdout,
                hybrid_info.stdout)

        # Hybrid resume covers convolution, embeddings, Adam moments and cursor state.
        full_hybrid = root / "hybrid-full.aigen"
        hybrid_arch = root / "hybrid.json"
        successful(run(trainer, "train", "--architecture", hybrid_arch,
                       "--data", hybrid_data, "--model", full_hybrid,
                       "--epochs", 3, "--batch-size", 3, "--learning-rate", "0.01",
                       "--seed", 44))
        paused_hybrid = root / "hybrid-paused.aigen"
        successful(run(trainer, "train", "--architecture", hybrid_arch,
                       "--data", hybrid_data, "--model", paused_hybrid,
                       "--epochs", 3, "--batch-size", 3, "--learning-rate", "0.01",
                       "--seed", 44, "--stop-after-batches", 1))
        checkpoint = root / "hybrid-paused.aigenckpt"
        checkpoint_info = successful(run(trainer, "info", "--checkpoint", checkpoint))
        require("optimizer: adam" in checkpoint_info.stdout, checkpoint_info.stdout)
        require("dataset_sha256:" in checkpoint_info.stdout, checkpoint_info.stdout)
        require("next_batch: 1" in checkpoint_info.stdout, checkpoint_info.stdout)
        wrong_data = root / "hybrid-wrong.csv"
        wrong_data.write_text(hybrid_csv.replace("0,0,0,0,0,1,0", "0,0,0,0,0,0,0", 1),
                              encoding="ascii")
        wrong = run(trainer, "resume", "--checkpoint", checkpoint, "--data", wrong_data,
                    "--model", paused_hybrid, "--epochs", 2)
        require(wrong.returncode == 1 and "different training data" in wrong.stderr,
                wrong.stderr)
        successful(run(trainer, "resume", "--checkpoint", checkpoint,
                       "--data", hybrid_data, "--model", paused_hybrid, "--epochs", 3))
        require(full_hybrid.read_bytes() == paused_hybrid.read_bytes(),
                "hybrid resumed model bytes differ")
        require((root / "hybrid-full.aigenckpt").read_bytes() == checkpoint.read_bytes(),
                "hybrid resumed checkpoint bytes differ")

        image_spec = architecture(trunk_units=2, image=True, image_output=True)
        image_targets = ("0,0,0,0,0,0\n1,1,1,1,1,1\n0,1,0,1,0,1\n1,0,1,0,1,0\n")
        image_model, _, _ = train_json(
            trainer, root, "image-output", image_spec, image_targets, epochs=30)
        image_predictions = successful(run(trainer, "predict", "--model", image_model,
                                           "--data", cnn_input))
        require(all(len(line.split(",")) == 2
                    for line in image_predictions.stdout.splitlines()), image_predictions.stdout)
        rejected = run(trainer, "predict", "--model", image_model,
                       "--data", cnn_input, "--probabilities")
        require(rejected.returncode == 2, "image output accepted class probabilities")

        bad_json = root / "bad.json"
        invalid_specs = [
            {"text": {}, "trunk": [], "output": {}, "unknown": 1},
            {"trunk": [], "output": {"type": "class", "classes": 2}},
            {"text": {"vocabulary_size": 2.0, "sequence_length": 1,
                      "embedding_size": 1}, "trunk": [],
             "output": {"type": "class", "classes": 2}},
        ]
        for spec in invalid_specs:
            bad_json.write_text(json.dumps(spec), encoding="utf-8")
            failed = run(trainer, "train", "--architecture", bad_json,
                         "--data", training, "--model", root / "bad.aigen")
            require(failed.returncode == 1, failed.stdout + failed.stderr)
        bad_json.write_text('{"text":{},"trunk":[],"trunk":[],"output":{}}',
                            encoding="ascii")
        duplicate = run(trainer, "train", "--architecture", bad_json,
                        "--data", training, "--model", root / "bad.aigen")
        require(duplicate.returncode == 1 and "duplicate field" in duplicate.stderr,
                duplicate.stderr)
        require(run(trainer).returncode == 2, "missing command must be usage error")
        require(run(trainer, "unknown").returncode == 2, "unknown command accepted")
        duplicate = run(trainer, "info", "--model", model, "--model", model)
        require(duplicate.returncode == 2, "duplicate option accepted")
        require(run(trainer, "--help").returncode == 0, "--help failed")

        if not args.skip_interrupt:
            real_interrupt(trainer, root)

    print("ai_gen_trainer smoke: dense/CNN/text/hybrid/image-output, exact resume, "
          "malformed input" + ("" if args.skip_interrupt else " and real interrupt") +
          " paths passed")


if __name__ == "__main__":
    main()
