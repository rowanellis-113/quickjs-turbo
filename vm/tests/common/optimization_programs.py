"""Bounded JS programs and independent expected observation sequences for Turbo's VM."""

import json
import random


def numeric(rng):
    value = rng.randint(-16, 16)
    expression = "x"
    steps = []
    for _ in range(rng.randint(2, 6)):
        op = rng.choice(["+", "-", "*"])
        n = rng.randint(1, 5)
        steps.append((op, n))
        expression = f"({expression} {op} {n})"
    # Evaluate the same arithmetic tree independently with exact Python integers.
    # The tree is bounded so every intermediate fits in a JS safe integer.
    items = [0, value, 2147483647, -2147483648]
    answers = []
    for x in items:
        v = x
        for op, n in steps:
            v = {"+": v + n, "-": v - n, "*": v * n}[op]
        answers.append([v, v < 0])
    return (
        f"""function hot(x) {{ const v = {expression}; return [v, v < 0]; }}
        for (let i = 0; i < 48; i++) hot(i);
        return [{json.dumps(items)}.map(hot), Object.is(-1 * 0, -0), Number.isNaN(0 / 0)];""",
        [answers, True, True],
    )


def properties(rng):
    name = rng.choice(["price", "cost", "amount"])
    n = rng.randint(-40, 40)
    order = ["own", "get", "proto", "absent", "own"]
    order += rng.choices(order, k=12)
    reads = 0
    expected = []
    for mode in order:
        reads += mode == "get"
        expected.append([{"own": n, "get": n, "proto": n + 1, "absent": "absent"}[mode], reads])
    return (
        f"""const proto = {{}}, o = Object.create(proto);
        let reads = 0;
        function read(p) {{ return p.{name}; }}
        o.{name} = {n};
        for (let i = 0; i < 48; i++) read(o);
        return {json.dumps(order)}.map(mode => {{
            delete o.{name}; delete proto.{name};
            if (mode === 'get') Object.defineProperty(o, '{name}', {{
                configurable: true, get() {{ reads++; return {n}; }}
            }});
            if (mode === 'own') o.{name} = {n};
            if (mode === 'proto') proto.{name} = {n + 1};
            const v = read(o);
            return [v === undefined ? 'absent' : v, reads];
        }});""",
        expected,
    )


def constructors(rng):
    n = rng.randint(1, 127)
    fields = rng.sample(["alpha", "beta", "gamma", "delta", "epsilon"], 3)
    a, b, c = fields
    return (
        f"""function Point(arg, count) {{
            this.{a} = arg; this.{b} = arg; this.{c} = count || {n};
        }}
        function make(arg, count) {{ return new Point(arg, count); }}
        const token = {{}}, rows = [];
        for (let i = 0; i < 64; i++) {{
            const p = make(token, i & 1);
            p.{a}.index = i;
            rows.push([p.{b} === token, p.{b}.index, p.{c}, p instanceof Point]);
        }}
        return rows;""",
        [[True, i, i % 2 or n, True] for i in range(64)],
    )


def constructor_forwarding(rng):
    first, second = rng.sample(["west", "east", "north", "south"], 2)
    default = rng.randint(3, 90)
    boundary = rng.randint(28, 45)
    return (
        f"""function Box() {{ this.initialize.apply(this, arguments); }}
        Box.prototype.initialize = function(value, n) {{
            this.{first} = value; this.{second} = n || {default};
        }};
        function make(value, n) {{ return new Box(value, n); }}
        const rows = [], token = {{}};
        for (let i = 0; i < 80; i++) {{
            if (i === {boundary}) {{
                Box.prototype.initialize = function(value, n) {{
                    this.{first} = value; this.{second} = (n || {default}) + 1;
                }};
            }}
            const p = make(token, i % 3);
            rows.push([p.{first} === token, p.{second}, p instanceof Box]);
        }}
        return rows;""",
        [[True, (i % 3 or default) + int(i >= boundary), True] for i in range(80)],
    )


def calls(rng):
    modes = ["direct", "apply", "spread", "catch"] + rng.choices(
        ["direct", "apply", "spread", "catch"], k=16
    )
    n = rng.randint(1, 99)
    return (
        f"""let finalized = 0;
        const receiver = {{n:{n}, run(a, b) {{ return this.n + a + b; }} }};
        function invoke(mode, i) {{
            const args = [i, 3];
            try {{
                if (mode === 'apply') return receiver.run.apply(receiver, args);
                if (mode === 'spread') return receiver.run(...args);
                if (mode === 'catch') throw i;
                return receiver.run(i, 3);
            }} catch (e) {{ return -e; }} finally {{ finalized++; }}
        }}
        return {json.dumps(modes)}.map((mode, i) => [invoke(mode, i), finalized]);""",
        [[-i if mode == "catch" else n + i + 3, i + 1] for i, mode in enumerate(modes)],
    )


def collections(rng):
    values = rng.sample(range(-30, 30), 9)
    slot = rng.randrange(2, len(values))
    sorted_values = sorted(v for i, v in enumerate(values) if i != slot)
    return (
        f"""const a = {json.dumps(values)}, key = {{}};
        delete a[{slot}];
        const map = new Map([[key, a]]), set = new Set(a);
        const b = map.get(key).slice().sort((x, y) => x - y);
        return [b.slice(0, -1), {slot} in a, b.length - 1 in b,
                set.has(undefined), set.size, map.has({{}})];""",
        [sorted_values, False, False, True, len(values), False],
    )


def buffers(rng):
    numbers = rng.sample(range(-1024, 1024), 12)
    return (
        f"""const bytes = new Uint8Array({json.dumps(numbers)});
        const view = new DataView(bytes.buffer, 2, 6);
        const before = [view.getUint16(1, true), view.getUint16(1, false)];
        bytes.subarray(0, 3).set(bytes.subarray(1, 4));
        return [before, Array.from(bytes)];""",
        [
            [
                (numbers[3] & 255) + ((numbers[4] & 255) << 8),
                ((numbers[3] & 255) << 8) + (numbers[4] & 255),
            ],
            [n & 255 for n in numbers[1:4] + numbers[3:]],
        ],
    )


def text(rng):
    head = rng.choice(["abc", "JS", "lambda"])
    count = rng.randint(2, 8)
    tail = "\U0001f680"
    return (
        f"""const obj = JSON.parse(JSON.stringify({{s:{json.dumps(head)}.repeat({count}) + '🚀'}}));
        const match = /^([A-Za-z]+)(.)$/u.exec(obj.s);
        return [match[1], match[2].codePointAt(0), obj.s.length, obj.s.slice(-2)];""",
        [head * count, ord(tail), len(head) * count + 2, tail],
    )


def integers(rng):
    a = (1 << rng.choice([31, 63, 64, 127, 191, 255])) + rng.randint(1, 200)
    b = rng.randint(2, 99)
    shift = rng.choice([0, 1, 31, 32, 63, 64])
    return (
        f"""const a = {a}n, b = {b}n;
        return [a/b, a%b, (-a) >> {shift}n, (a*b)/b].map(String);""",
        list(map(str, [a // b, a % b, (-a) >> shift, a])),
    )


def iteration(rng):
    values = rng.sample(range(1, 60), 12)
    limit = rng.randint(2, len(values) - 1)
    return (
        f"""let closed = 0, sum = 0;
        function* sequence() {{ try {{ yield* {values}; }} finally {{ closed++; }} }}
        const reads = [];
        for (const v of sequence()) {{ sum += v; reads.push(sum); if (reads.length == {limit}) break; }}
        return [reads, closed];""",
        [[sum(values[:i]) for i in range(1, limit + 1)], 1],
    )


def jobs(rng):
    values = rng.sample(range(1, 80), 5)
    return (
        f"""const log = [];
        async function step(n) {{
            log.push(n); const v = await Promise.resolve(n + 1);
            try {{ return v; }} finally {{ log.push(-v); }}
        }}
        const out = await Promise.all({values}.map(step));
        return [log, out];""",
        [values + [-(v + 1) for v in values], [v + 1 for v in values]],
    )


def coroutine_arithmetic(rng):
    initial = rng.sample(range(1, 31), 4)
    a, b, c, d = initial
    expected = []
    for _ in range(12):
        a += b
        b -= 1
        c = (c * 3 + d) % 61
        d = (c | (a & 15)) ^ 4
        expected.append([a, b, c, d, a >= c, a != d, -c, ~d, d >> 2])
    return (
        f"""function* calc(a,b,c,d) {{
            for (let i=0;i<12;i++) {{
                a += b; b--; c = (c*3+d)%61; d = (c | (a & 15)) ^ 4;
                yield [a, b, c, d, a>=c, a!==d, -c, ~d, d>>2];
            }}
        }}
        return Array.from(calc(...{json.dumps(initial)}));""",
        expected,
    )


FAMILIES = (
    numeric,
    properties,
    constructors,
    calls,
    collections,
    buffers,
    text,
    integers,
    iteration,
    jobs,
    coroutine_arithmetic,
    constructor_forwarding,
)


def program(seed, family=None):
    source, expected = [], []
    for build in FAMILIES:
        name = build.__name__
        if family and name != family:
            continue
        body, result = build(random.Random(f"turbo-v1/{seed}/{name}"))
        source.append(f"rows.push([{json.dumps(name)}, await (async function() {{ {body} }})()]);")
        expected.append([name, result])
    script = '"use strict";\n(async function() {\nconst rows = [];\n'
    script += "\n".join(source) + "\nconsole.log(JSON.stringify(rows));\n})();\n"
    return script, expected
