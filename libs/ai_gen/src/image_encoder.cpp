#include "model_impl.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace ws::ai_gen::detail {
namespace {

using Matrix = ws::math::Matrix<float>;

std::size_t flat_index(const ImageShape& shape, std::size_t channel,
                       std::size_t y, std::size_t x) {
    return (channel * shape.height + y) * shape.width + x;
}

ImageShape convolution_shape(const ImageShape& input, const Conv2DSpec& conv) {
    const std::size_t padded_h = input.height + 2 * conv.padding_height;
    const std::size_t padded_w = input.width + 2 * conv.padding_width;
    return {conv.output_channels,
            (padded_h - conv.kernel_height) / conv.stride_height + 1,
            (padded_w - conv.kernel_width) / conv.stride_width + 1};
}

ImageShape pool_shape(const ImageShape& input, const Pool2DSpec& pool) {
    const std::size_t stride_h = pool.stride_height == 0
                                     ? pool.kernel_height
                                     : pool.stride_height;
    const std::size_t stride_w = pool.stride_width == 0
                                     ? pool.kernel_width
                                     : pool.stride_width;
    return {input.channels,
            (input.height - pool.kernel_height) / stride_h + 1,
            (input.width - pool.kernel_width) / stride_w + 1};
}

bool batch_shape(std::size_t rows, const ImageShape& shape,
                 std::size_t& volume, std::size_t& count) {
    return image_volume(shape, volume) && checked_multiply(rows, volume, count);
}

}  // namespace

ws::core::Result<Matrix> forward_image(
    const MultimodalSpec& spec, const std::vector<Model::Impl::ConvLayer>& layers,
    const MultimodalInputs& inputs, Model::Impl::MultimodalForwardPass& cache) {
    if (!spec.image) {
        return fail(AiGenError::exception, "image forward without an image encoder");
    }
    std::size_t input_volume = 0;
    std::size_t input_count = 0;
    if (!batch_shape(inputs.rows, spec.image->input, input_volume, input_count) ||
        inputs.images.size() != input_count) {
        return fail(AiGenError::invalid_argument, "invalid image batch dimensions");
    }
    Matrix current(inputs.rows, input_volume);
    for (std::size_t r = 0; r < inputs.rows; ++r) {
        for (std::size_t c = 0; c < input_volume; ++c) {
            current(r, c) = inputs.images[r * input_volume + c];
        }
    }

    cache.image_layers.clear();
    cache.image_layers.reserve(spec.image->layers.size());
    std::size_t convolution = 0;
    ImageShape shape = spec.image->input;
    for (std::size_t operation = 0; operation < spec.image->layers.size(); ++operation) {
        Model::Impl::ImageLayerPass pass;
        pass.input_shape = shape;
        pass.input = current;
        if (const auto* conv = std::get_if<Conv2DSpec>(&spec.image->layers[operation])) {
            if (convolution >= layers.size()) {
                return fail(AiGenError::invalid_model, "missing convolution parameters");
            }
            const auto& parameters = layers[convolution++];
            shape = convolution_shape(shape, *conv);
            pass.output_shape = shape;
            const std::size_t patch_width = pass.input_shape.channels *
                                            conv->kernel_height * conv->kernel_width;
            std::size_t patch_rows = 0;
            std::size_t patches_per_sample = 0;
            std::size_t output_volume = 0;
            std::size_t output_count = 0;
            if (!checked_multiply(shape.height, shape.width, patches_per_sample) ||
                !checked_multiply(inputs.rows, patches_per_sample, patch_rows) ||
                !batch_shape(inputs.rows, shape, output_volume, output_count) ||
                parameters.weights.rows() != patch_width ||
                parameters.weights.cols() != shape.channels ||
                parameters.biases.size() != shape.channels) {
                return fail(AiGenError::invalid_argument,
                            "convolution working shape overflows or disagrees");
            }
            pass.columns = Matrix(patch_rows, patch_width);
            for (std::size_t b = 0; b < inputs.rows; ++b) {
                for (std::size_t oy = 0; oy < shape.height; ++oy) {
                    for (std::size_t ox = 0; ox < shape.width; ++ox) {
                        const std::size_t patch =
                            (b * shape.height + oy) * shape.width + ox;
                        for (std::size_t ic = 0; ic < pass.input_shape.channels; ++ic) {
                            for (std::size_t ky = 0; ky < conv->kernel_height; ++ky) {
                                for (std::size_t kx = 0; kx < conv->kernel_width; ++kx) {
                                    const std::size_t column =
                                        (ic * conv->kernel_height + ky) *
                                            conv->kernel_width +
                                        kx;
                                    const std::size_t raw_y = oy * conv->stride_height + ky;
                                    const std::size_t raw_x = ox * conv->stride_width + kx;
                                    float value = 0.0F;
                                    if (raw_y >= conv->padding_height &&
                                        raw_x >= conv->padding_width) {
                                        const std::size_t iy = raw_y - conv->padding_height;
                                        const std::size_t ix = raw_x - conv->padding_width;
                                        if (iy < pass.input_shape.height &&
                                            ix < pass.input_shape.width) {
                                            value = pass.input(
                                                b, flat_index(pass.input_shape, ic, iy, ix));
                                        }
                                    }
                                    pass.columns(patch, column) = value;
                                }
                            }
                        }
                    }
                }
            }
            pass.preactivations = pass.columns * parameters.weights;
            Matrix activated(inputs.rows, output_volume);
            for (std::size_t p = 0; p < patch_rows; ++p) {
                const std::size_t b = p / patches_per_sample;
                const std::size_t within = p % patches_per_sample;
                for (std::size_t oc = 0; oc < shape.channels; ++oc) {
                    pass.preactivations(p, oc) += parameters.biases[oc];
                    if (!std::isfinite(pass.preactivations(p, oc))) {
                        return fail(AiGenError::numerical_failure,
                                    "non-finite convolution preactivation");
                    }
                    const float value = activate(conv->activation,
                                                 pass.preactivations(p, oc));
                    if (!std::isfinite(value)) {
                        return fail(AiGenError::numerical_failure,
                                    "non-finite convolution activation");
                    }
                    activated(b, oc * patches_per_sample + within) = value;
                }
            }
            current = std::move(activated);
        } else if (const auto* pool = std::get_if<Pool2DSpec>(
                       &spec.image->layers[operation])) {
            shape = pool_shape(shape, *pool);
            pass.output_shape = shape;
            const std::size_t stride_h = pool->stride_height == 0
                                             ? pool->kernel_height
                                             : pool->stride_height;
            const std::size_t stride_w = pool->stride_width == 0
                                             ? pool->kernel_width
                                             : pool->stride_width;
            std::size_t output_volume = 0;
            std::size_t output_count = 0;
            std::size_t output_plane = 0;
            if (!batch_shape(inputs.rows, shape, output_volume, output_count) ||
                !checked_multiply(shape.height, shape.width, output_plane)) {
                return fail(AiGenError::invalid_argument, "pooling output shape overflow");
            }
            Matrix pooled(inputs.rows, output_volume);
            if (pool->kind == PoolKind::max) {
                pass.pool_indices.assign(inputs.rows * output_volume, 0);
            }
            const float average_scale =
                1.0F / static_cast<float>(pool->kernel_height * pool->kernel_width);
            for (std::size_t b = 0; b < inputs.rows; ++b) {
                for (std::size_t c = 0; c < shape.channels; ++c) {
                    for (std::size_t oy = 0; oy < shape.height; ++oy) {
                        for (std::size_t ox = 0; ox < shape.width; ++ox) {
                            float value = pool->kind == PoolKind::max
                                              ? -std::numeric_limits<float>::infinity()
                                              : 0.0F;
                            std::size_t source = 0;
                            for (std::size_t ky = 0; ky < pool->kernel_height; ++ky) {
                                for (std::size_t kx = 0; kx < pool->kernel_width; ++kx) {
                                    const std::size_t iy = oy * stride_h + ky;
                                    const std::size_t ix = ox * stride_w + kx;
                                    const std::size_t index =
                                        flat_index(pass.input_shape, c, iy, ix);
                                    const float candidate = pass.input(b, index);
                                    if (pool->kind == PoolKind::max) {
                                        // Strict comparison gives the lowest flat
                                        // source index when maximum values tie.
                                        if (candidate > value) {
                                            value = candidate;
                                            source = index;
                                        }
                                    } else {
                                        value += candidate;
                                    }
                                }
                            }
                            if (pool->kind == PoolKind::average) value *= average_scale;
                            if (!std::isfinite(value)) {
                                return fail(AiGenError::numerical_failure,
                                            "non-finite pooling output");
                            }
                            const std::size_t within =
                                (c * shape.height + oy) * shape.width + ox;
                            pooled(b, within) = value;
                            if (pool->kind == PoolKind::max) {
                                pass.pool_indices[b * output_volume + within] = source;
                            }
                        }
                    }
                }
            }
            current = std::move(pooled);
        } else {
            return fail(AiGenError::invalid_model, "unknown image operation");
        }
        cache.image_layers.push_back(std::move(pass));
    }
    cache.image_flat = current;
    return current;
}

ws::core::Status backward_image(
    const MultimodalSpec& spec, const std::vector<Model::Impl::ConvLayer>& layers,
    const MultimodalInputs& inputs, const Model::Impl::MultimodalForwardPass& cache,
    const Matrix& output_gradient, MultimodalGradients& gradients) {
    if (!spec.image || cache.image_layers.size() != spec.image->layers.size()) {
        return fail(AiGenError::exception, "invalid image backward cache");
    }
    gradients.conv_weights.resize(layers.size());
    gradients.conv_biases.resize(layers.size());
    Matrix delta = output_gradient;
    std::size_t convolution = layers.size();
    for (std::size_t operation = spec.image->layers.size(); operation-- > 0;) {
        const auto& pass = cache.image_layers[operation];
        std::size_t input_volume = 0;
        std::size_t input_count = 0;
        std::size_t output_volume = 0;
        std::size_t output_count = 0;
        if (!batch_shape(inputs.rows, pass.input_shape, input_volume, input_count) ||
            !batch_shape(inputs.rows, pass.output_shape, output_volume, output_count) ||
            delta.rows() != inputs.rows || delta.cols() != output_volume) {
            return fail(AiGenError::exception, "image backward shape mismatch");
        }
        Matrix input_delta(inputs.rows, input_volume);
        if (const auto* pool = std::get_if<Pool2DSpec>(&spec.image->layers[operation])) {
            const std::size_t stride_h = pool->stride_height == 0
                                             ? pool->kernel_height
                                             : pool->stride_height;
            const std::size_t stride_w = pool->stride_width == 0
                                             ? pool->kernel_width
                                             : pool->stride_width;
            const float average_scale =
                1.0F / static_cast<float>(pool->kernel_height * pool->kernel_width);
            for (std::size_t b = 0; b < inputs.rows; ++b) {
                for (std::size_t c = 0; c < pass.output_shape.channels; ++c) {
                    for (std::size_t oy = 0; oy < pass.output_shape.height; ++oy) {
                        for (std::size_t ox = 0; ox < pass.output_shape.width; ++ox) {
                            const std::size_t output_index =
                                (c * pass.output_shape.height + oy) *
                                    pass.output_shape.width +
                                ox;
                            const float gradient = delta(b, output_index);
                            if (pool->kind == PoolKind::max) {
                                const std::size_t source = pass.pool_indices[
                                    b * output_volume + output_index];
                                input_delta(b, source) += gradient;
                            } else {
                                for (std::size_t ky = 0; ky < pool->kernel_height; ++ky) {
                                    for (std::size_t kx = 0; kx < pool->kernel_width; ++kx) {
                                        const std::size_t source = flat_index(
                                            pass.input_shape, c, oy * stride_h + ky,
                                            ox * stride_w + kx);
                                        input_delta(b, source) += gradient * average_scale;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        } else if (const auto* conv = std::get_if<Conv2DSpec>(
                       &spec.image->layers[operation])) {
            if (convolution == 0) {
                return fail(AiGenError::exception, "convolution backward index underflow");
            }
            --convolution;
            const auto& parameters = layers[convolution];
            const std::size_t patch_width = pass.input_shape.channels *
                                            conv->kernel_height * conv->kernel_width;
            const std::size_t output_plane = pass.output_shape.height *
                                             pass.output_shape.width;
            const std::size_t patch_rows = inputs.rows * output_plane;
            if (pass.columns.rows() != patch_rows ||
                pass.columns.cols() != patch_width ||
                pass.preactivations.rows() != patch_rows ||
                pass.preactivations.cols() != pass.output_shape.channels) {
                return fail(AiGenError::exception, "convolution backward cache mismatch");
            }
            Matrix patch_delta(patch_rows, pass.output_shape.channels);
            for (std::size_t p = 0; p < patch_rows; ++p) {
                const std::size_t b = p / output_plane;
                const std::size_t within = p % output_plane;
                for (std::size_t oc = 0; oc < pass.output_shape.channels; ++oc) {
                    const float activated = activate(conv->activation,
                                                     pass.preactivations(p, oc));
                    patch_delta(p, oc) =
                        delta(b, oc * output_plane + within) *
                        activation_derivative(conv->activation,
                                              pass.preactivations(p, oc), activated);
                }
            }
            gradients.conv_weights[convolution] =
                pass.columns.transpose() * patch_delta;
            gradients.conv_biases[convolution].assign(parameters.biases.size(), 0.0F);
            for (std::size_t p = 0; p < patch_rows; ++p) {
                for (std::size_t oc = 0; oc < parameters.biases.size(); ++oc) {
                    gradients.conv_biases[convolution][oc] += patch_delta(p, oc);
                }
            }
            const Matrix column_delta = patch_delta * parameters.weights.transpose();
            for (std::size_t p = 0; p < patch_rows; ++p) {
                const std::size_t b = p / output_plane;
                const std::size_t within = p % output_plane;
                const std::size_t oy = within / pass.output_shape.width;
                const std::size_t ox = within % pass.output_shape.width;
                for (std::size_t ic = 0; ic < pass.input_shape.channels; ++ic) {
                    for (std::size_t ky = 0; ky < conv->kernel_height; ++ky) {
                        for (std::size_t kx = 0; kx < conv->kernel_width; ++kx) {
                            const std::size_t raw_y = oy * conv->stride_height + ky;
                            const std::size_t raw_x = ox * conv->stride_width + kx;
                            if (raw_y < conv->padding_height ||
                                raw_x < conv->padding_width) {
                                continue;
                            }
                            const std::size_t iy = raw_y - conv->padding_height;
                            const std::size_t ix = raw_x - conv->padding_width;
                            if (iy >= pass.input_shape.height ||
                                ix >= pass.input_shape.width) {
                                continue;
                            }
                            const std::size_t column =
                                (ic * conv->kernel_height + ky) * conv->kernel_width + kx;
                            input_delta(b, flat_index(pass.input_shape, ic, iy, ix)) +=
                                column_delta(p, column);
                        }
                    }
                }
            }
        } else {
            return fail(AiGenError::invalid_model, "unknown image operation");
        }
        for (std::size_t r = 0; r < input_delta.rows(); ++r) {
            for (std::size_t c = 0; c < input_delta.cols(); ++c) {
                if (!std::isfinite(input_delta(r, c))) {
                    return fail(AiGenError::numerical_failure,
                                "non-finite image input gradient");
                }
            }
        }
        delta = std::move(input_delta);
    }
    if (convolution != 0) {
        return fail(AiGenError::exception, "unused convolution backward parameters");
    }
    return {};
}

}  // namespace ws::ai_gen::detail
