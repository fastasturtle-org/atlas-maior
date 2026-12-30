export type Listener<S> = (state: S, previous: S) => void;

export interface Store<S> {
  get(): S;
  /** Merges a patch into the state and notifies listeners once, if anything changed. */
  update(patch: Partial<S> | ((state: S) => Partial<S>)): void;
  /** Publish one last state, detach listeners and ignore late updates. */
  finish(last: S): void;
  subscribe(listener: Listener<S>): () => void;
}

/**
 * A minimal one-way store. Listeners see the new and the previous state and
 * compare the slices they render. An update from inside a listener is applied
 * after the current round, so every listener sees states in order.
 */
export function createStore<S extends object>(initial: S): Store<S> {
  let state = initial;
  let notified = initial;
  let notifying = false;
  let finished = false;
  const listeners = new Set<Listener<S>>();

  function flush(): void {
    notifying = true;
    try {
      while (notified !== state) {
        const previous = notified;
        const current = state;
        notified = current;
        for (const listener of [...listeners]) listener(current, previous);
      }
    } finally {
      notifying = false;
      if (finished) listeners.clear();
    }
  }

  return {
    get: () => state,
    update(patch) {
      if (finished) return;
      const values = typeof patch === "function" ? patch(state) : patch;
      let changed = false;
      for (const key of Object.keys(values) as (keyof S)[]) {
        if (!Object.is(state[key], values[key])) {
          changed = true;
          break;
        }
      }
      if (!changed) return;
      state = { ...state, ...values };
      if (!notifying) flush();
    },
    finish(last) {
      if (finished) return;
      finished = true;
      state = last;
      if (!notifying) flush();
    },
    subscribe(listener) {
      if (!finished) listeners.add(listener);
      return () => listeners.delete(listener);
    },
  };
}

/** Whether any of these fields of the state changed (by identity). */
export function changed<S>(state: S, previous: S, ...keys: (keyof S)[]): boolean {
  return keys.some((key) => state[key] !== previous[key]);
}
