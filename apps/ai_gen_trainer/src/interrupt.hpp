#pragma once

[[nodiscard]] bool install_interrupt_handler();
[[nodiscard]] bool interrupt_requested() noexcept;
void restore_interrupt_handler() noexcept;
