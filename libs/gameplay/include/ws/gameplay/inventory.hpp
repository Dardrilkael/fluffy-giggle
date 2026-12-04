#pragma once

// Fixed-capacity, value-semantic inventory and crafting primitives.
// All hot operations are inline over std::array: no allocations, virtual
// dispatch, hash maps, or per-slot indirection are introduced.

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace ws::gameplay {

template <class Item>
struct ItemStack {
  Item item{};
  std::uint16_t count = 0;
  // Damage taken by a tool. Ordinary items stay at 0; only stacks with
  // equal wear merge, so a damaged tool never folds into a fresh stack.
  std::uint16_t wear = 0;

  [[nodiscard]] constexpr bool empty() const noexcept { return count == 0; }
};

// Applies wear to a tool stack. Returns true when the tool broke: the slot
// is then cleared (count 0, wear 0). max_wear == 0 means unbreakable - the
// bare hand - and an empty slot is never damaged.
template <class Item>
constexpr bool damage_tool(ItemStack<Item>& stack, std::uint16_t max_wear,
                           std::uint16_t amount = 1) noexcept {
  if (stack.empty() || max_wear == 0) return false;
  const auto total = static_cast<std::uint32_t>(stack.wear) + amount;
  if (total >= max_wear) {
    stack = {};
    return true;
  }
  stack.wear = static_cast<std::uint16_t>(total);
  return false;
}

// Uses left before the tool breaks; 0 for an empty slot or a broken tool.
template <class Item>
[[nodiscard]] constexpr std::uint16_t remaining_durability(
    const ItemStack<Item>& stack, std::uint16_t max_wear) noexcept {
  if (stack.empty() || stack.wear >= max_wear) return 0;
  return static_cast<std::uint16_t>(max_wear - stack.wear);
}

template <class Item, std::size_t SlotCount, std::uint16_t MaxStack>
class Inventory {
  static_assert(SlotCount > 0, "an inventory needs at least one slot");
  static_assert(MaxStack > 0, "a stack needs positive capacity");
  static_assert(SlotCount <=
                    std::numeric_limits<std::uint16_t>::max() / MaxStack,
                "the total inventory count must fit in uint16_t");

 public:
  using item_type = Item;
  using stack_type = ItemStack<Item>;
  static constexpr std::size_t kSlotCount = SlotCount;
  static constexpr std::uint16_t kMaxStackSize = MaxStack;

  [[nodiscard]] constexpr const stack_type& slot(
      std::size_t index) const noexcept {
    return slots_[index < SlotCount ? index : 0];
  }

  // Mutable slot access for per-slot state beyond the count - tool wear.
  // Bounds follow slot(); callers use damage_tool() rather than writing
  // the fields directly.
  [[nodiscard]] constexpr stack_type& mutable_slot(
      std::size_t index) noexcept {
    return slots_[index < SlotCount ? index : 0];
  }

  [[nodiscard]] constexpr std::size_t size() const noexcept {
    return SlotCount;
  }

  constexpr void swap_slots(std::size_t a, std::size_t b) noexcept {
    if (a >= SlotCount || b >= SlotCount || a == b) return;
    const stack_type tmp = slots_[a];
    slots_[a] = slots_[b];
    slots_[b] = tmp;
  }

  // Adds as much as possible, merging matching stacks before using empty
  // slots. Only unworn stacks merge: the incoming amount carries no wear,
  // so folding it into a damaged tool would destroy the damage record.
  // Tools enter through add_unstackable() instead. The returned amount is
  // the number accepted.
  [[nodiscard]] constexpr std::uint16_t add(
      Item item, std::uint16_t amount) noexcept {
    const std::uint16_t requested = amount;
    for (auto& stack : slots_) {
      if (stack.count != 0 && stack.item == item && stack.wear == 0 &&
          stack.count < MaxStack) {
        const auto moved = static_cast<std::uint16_t>(
            amount < MaxStack - stack.count ? amount
                                            : MaxStack - stack.count);
        stack.count = static_cast<std::uint16_t>(stack.count + moved);
        amount = static_cast<std::uint16_t>(amount - moved);
        if (amount == 0) return requested;
      }
    }
    for (auto& stack : slots_) {
      if (stack.count == 0) {
        const auto moved = static_cast<std::uint16_t>(
            amount < MaxStack ? amount : MaxStack);
        stack = stack_type{item, moved};
        amount = static_cast<std::uint16_t>(amount - moved);
        if (amount == 0) return requested;
      }
    }
    return static_cast<std::uint16_t>(requested - amount);
  }

  // Places ONE unworn item into an empty slot: tools never share a slot,
  // because wear is per stack. False when no slot is free.
  [[nodiscard]] constexpr bool add_unstackable(Item item) noexcept {
    for (auto& stack : slots_) {
      if (stack.count == 0) {
        stack = stack_type{item, 1, 0};
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] constexpr std::uint16_t count(Item item) const noexcept {
    std::uint16_t total = 0;
    for (const auto& stack : slots_) {
      if (stack.count != 0 && stack.item == item) {
        total = static_cast<std::uint16_t>(total + stack.count);
      }
    }
    return total;
  }

  [[nodiscard]] constexpr bool has(
      Item item, std::uint16_t amount) const noexcept {
    return count(item) >= amount;
  }

  [[nodiscard]] constexpr bool remove(
      Item item, std::uint16_t amount) noexcept {
    if (!has(item, amount)) return false;
    for (auto& stack : slots_) {
      if (stack.count == 0 || stack.item != item) continue;
      const auto moved = static_cast<std::uint16_t>(
          stack.count < amount ? stack.count : amount);
      stack.count = static_cast<std::uint16_t>(stack.count - moved);
      amount = static_cast<std::uint16_t>(amount - moved);
      if (stack.count == 0) stack = {};
      if (amount == 0) return true;
    }
    return true;
  }

  // Removes only from the requested slot. Failure leaves every slot intact.
  [[nodiscard]] constexpr bool remove_from_slot(
      std::size_t index, std::uint16_t amount) noexcept {
    if (index >= SlotCount) return false;
    auto& stack = slots_[index];
    if (stack.count < amount) return false;
    if (amount == 0) return true;
    stack.count = static_cast<std::uint16_t>(stack.count - amount);
    if (stack.count == 0) stack = {};
    return true;
  }

 private:
  std::array<stack_type, SlotCount> slots_{};
};

template <class Item>
struct Ingredient {
  Item item{};
  std::uint16_t count = 0;
};

template <class Item, std::size_t MaxIngredients>
struct Recipe {
  std::array<Ingredient<Item>, MaxIngredients> ingredients{};
  std::size_t ingredient_count = 0;
  Item output{};
  std::uint16_t output_count = 1;
};

// Checks repeated ingredient types cumulatively. This matters for generic
// recipes even though a small starter recipe book may not repeat an item.
template <class Item, std::size_t SlotCount, std::uint16_t MaxStack,
          std::size_t MaxIngredients>
[[nodiscard]] constexpr bool can_craft(
    const Inventory<Item, SlotCount, MaxStack>& inventory,
    const Recipe<Item, MaxIngredients>& recipe) noexcept {
  if (recipe.ingredient_count > MaxIngredients || recipe.output_count == 0) {
    return false;
  }

  for (std::size_t i = 0; i < recipe.ingredient_count; ++i) {
    const Item item = recipe.ingredients[i].item;
    std::uint32_t required = 0;
    bool seen_before = false;
    for (std::size_t previous = 0; previous < i; ++previous) {
      if (recipe.ingredients[previous].item == item) {
        seen_before = true;
        break;
      }
    }
    if (seen_before) continue;

    for (std::size_t j = i; j < recipe.ingredient_count; ++j) {
      if (recipe.ingredients[j].item == item) {
        if (recipe.ingredients[j].count == 0) return false;
        required += recipe.ingredients[j].count;
      }
    }
    if (required > inventory.count(item)) return false;
  }
  return true;
}

template <class Item, std::size_t SlotCount, std::uint16_t MaxStack,
          std::size_t MaxIngredients>
[[nodiscard]] constexpr bool craft(
    Inventory<Item, SlotCount, MaxStack>& inventory,
    const Recipe<Item, MaxIngredients>& recipe) noexcept {
  if (!can_craft(inventory, recipe)) return false;

  // Work on a stack-local copy: failure to fit the output never consumes
  // ingredients. This also means a recipe can free slots for its output.
  Inventory<Item, SlotCount, MaxStack> after = inventory;
  for (std::size_t i = 0; i < recipe.ingredient_count; ++i) {
    if (!after.remove(recipe.ingredients[i].item,
                      recipe.ingredients[i].count)) {
      return false;
    }
  }
  if (after.add(recipe.output, recipe.output_count) != recipe.output_count) {
    return false;
  }
  inventory = after;
  return true;
}

// The single-tool variant of craft(): the output is one unworn item in its
// own slot, so durability is never shared between two tools. Same
// transaction rule - a full inventory leaves the ingredients untouched.
template <class Item, std::size_t SlotCount, std::uint16_t MaxStack,
          std::size_t MaxIngredients>
[[nodiscard]] constexpr bool craft_unstackable(
    Inventory<Item, SlotCount, MaxStack>& inventory,
    const Recipe<Item, MaxIngredients>& recipe) noexcept {
  if (recipe.output_count != 1 || !can_craft(inventory, recipe)) return false;
  Inventory<Item, SlotCount, MaxStack> after = inventory;
  for (std::size_t i = 0; i < recipe.ingredient_count; ++i) {
    if (!after.remove(recipe.ingredients[i].item,
                      recipe.ingredients[i].count)) {
      return false;
    }
  }
  if (!after.add_unstackable(recipe.output)) return false;
  inventory = after;
  return true;
}

}  // namespace ws::gameplay
