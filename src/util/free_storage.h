#pragma once

namespace maior {

// Gives the memory of a container back now: clear() keeps the capacity.
template <class Container>
void free_storage(Container& container) {
  Container empty(container.get_allocator());
  container.swap(empty);
}

}  // namespace maior
