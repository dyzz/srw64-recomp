"""Conditions of the original stage scripts, as sums of products (used by export_stages.py).

A condition is a frozenset of clauses (any of them), a clause a frozenset of literals (all of
them), a literal (atom, op, value) with op one of = != < >=. TRUE is the one empty clause,
FALSE no clause. An atom is a tuple such as ("var", 128), ("state", 38), ("hero",).

The scripts compute with one accumulator and 2-bit variables, so what a test means depends on
what the event wrote before it. A Value is that history: guarded alternatives, each a constant
or an atom plus an offset (3E0E / 3E0F count a variable up or down, modulo 4).
"""
from __future__ import annotations

TRUE = frozenset({frozenset()})
FALSE = frozenset()
FLIP = {"=": "!=", "!=": "=", "<": ">=", ">=": "<"}
HEROES = ("ark", "selain", "brad", "manami")
# The values a story variable (0-99) ever takes, filled in by export_stages.py; a test against
# one it never takes says nothing.
STORY_VALUES: dict[int, tuple] = {}


def domain(atom: tuple) -> tuple | None:
    if atom[0] == "var":
        return STORY_VALUES.get(atom[1], (0, 1, 2, 3))
    if atom[0] == "hero":
        return HEROES
    if atom[0] == "state":
        return (0, 1, 3)
    if atom[0] == "choice":
        return tuple(range(atom[2]))
    return None


def holds(value, op, against) -> bool:
    return {"=": value == against, "!=": value != against}[op] if op in ("=", "!=") else (value < against if op == "<" else value >= against)


def tidy(clause) -> frozenset | None:
    """The clause without what its other literals already say; None if it cannot hold."""
    by_atom: dict[tuple, list] = {}
    for atom, op, value in clause:
        by_atom.setdefault(atom, []).append((op, value))
    out = set()
    for atom, tests in by_atom.items():
        values = domain(atom)
        if values is None:
            equal = {v for op, v in tests if op == "="}
            if len(equal) > 1 or any(not holds(next(iter(equal)), op, v) for op, v in tests if equal):
                return None
            low = [v for op, v in tests if op == ">="]
            high = [v for op, v in tests if op == "<"]
            if low and high and max(low) >= min(high):
                return None
            if equal:
                out.add((atom, "=", next(iter(equal))))
                continue
            out |= {(atom, op, v) for op, v in tests if op == "!="}
            if low:
                out.add((atom, ">=", max(low)))
            if high:
                out.add((atom, "<", min(high)))
            continue
        left = [v for v in values if all(holds(v, op, a) for op, a in tests)]
        if not left:
            return None
        if len(left) == len(values):
            continue
        if len(left) == 1:
            out.add((atom, "=", left[0]))
        else:
            out |= {(atom, "!=", v) for v in values if v not in left}
    return frozenset(out)


def simplify(clauses) -> frozenset:
    done = {c for c in map(tidy, clauses) if c is not None}
    changed = True
    while changed:
        changed = False
        done = {c for c in done if not any(o < c for o in done)}
        # "A, or not A and B" is "A, or B".
        for a in [c for c in done if len(c) == 1]:
            ((atom, op, value),) = a
            for b in [c for c in done if c != a and any(x[0] == atom for x in c)]:
                asked = [x for x in b if x[0] == atom]
                values = domain(atom)
                rest = [v for v in values if not holds(v, op, value)] if values else None
                if all(holds(v, o, x) for v in rest for _, o, x in asked) if values else asked == [(atom, FLIP[op], value)]:
                    done = (done - {b}) | {b - set(asked)}
                    changed = True
        for a in sorted(done, key=lambda c: (len(c), repr(sorted(map(repr, c))))):
            for b in done:
                if a == b:
                    continue
                # Two clauses that differ in what they ask of one atom are one clause that asks
                # for either.
                atoms_a, atoms_b = {x[0] for x in a - b}, {x[0] for x in b - a}
                if len(atoms_a | atoms_b) != 1:
                    continue
                atom = next(iter(atoms_a | atoms_b))
                values = domain(atom)
                rest = frozenset(x for x in a if x[0] != atom)
                if rest != frozenset(x for x in b if x[0] != atom):
                    continue
                if values is None:
                    pair_a, pair_b = [x for x in a if x[0] == atom], [x for x in b if x[0] == atom]
                    if len(pair_a) == len(pair_b) == 1 and pair_a[0][2] == pair_b[0][2] and FLIP[pair_a[0][1]] == pair_b[0][1]:
                        merged = rest
                    else:
                        continue
                else:
                    ok = {v for v in values for c in (a, b) if all(holds(v, op, x) for at, op, x in c if at == atom)}
                    merged = tidy(rest | {(atom, "!=", v) for v in values if v not in ok})
                done = (done - {a, b}) | {merged}
                changed = True
                break
            if changed:
                break
    return frozenset(done)


def both(*conditions) -> frozenset:
    out = TRUE
    for c in conditions:
        out = simplify(a | b for a in out for b in c)
    return out


def either(*conditions) -> frozenset:
    return simplify(clause for c in conditions for clause in c)


def negate(condition) -> frozenset:
    return both(*(frozenset(frozenset({(atom, FLIP[op], value)}) for atom, op, value in clause) for clause in condition)) if condition else TRUE


def test(atom, op, value) -> frozenset:
    return simplify([frozenset({(atom, op, value)})])


class Value:
    def __init__(self, alternatives):
        self.alternatives = alternatives        # [(condition, constant | (atom, offset))]

    @staticmethod
    def of(atom) -> "Value":
        return Value([(TRUE, (atom, 0))])

    def assign(self, condition, value) -> "Value":
        """The value after an assignment that runs only where the condition holds."""
        other = negate(condition)
        new = value.alternatives if isinstance(value, Value) else [(TRUE, value)]
        kept = [(both(c, condition), v) for c, v in new] + [(both(c, other), v) for c, v in self.alternatives]
        return Value([(c, v) for c, v in kept if c])

    def plus(self, n: int) -> "Value":
        return Value([(c, (v + n) % 4 if isinstance(v, int) else (v[0], v[1] + n)) for c, v in self.alternatives])

    def test(self, op, against) -> frozenset:
        parts = []
        for c, v in self.alternatives:
            if isinstance(v, int):
                parts.append(c if holds(v, op, against) else FALSE)
            elif v[1] == 0:
                parts.append(both(c, test(v[0], op, against)))
            else:
                parts.append(both(c, either(*(test(v[0], "=", x) for x in range(4) if holds((x + v[1]) % 4, op, against)))))
        return either(*parts)

    def constant(self):
        values = {v for _, v in self.alternatives if isinstance(v, int)}
        return next(iter(values)) if len(values) == 1 and all(isinstance(v, int) for _, v in self.alternatives) else None


def substitute(condition, state: dict) -> frozenset:
    """The condition as asked right after an event left the variables in this state."""
    return either(*(both(*(state[a].test(op, v) if a in state else test(a, op, v) for a, op, v in clause)) for clause in condition))
