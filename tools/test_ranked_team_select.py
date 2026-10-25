"""Verify the generated name binding and execute its APT instructions with fixture users."""
import struct
from frontend_asset_probe import unpack
from test_branding_assets import entries


class User:
    def __init__(self, name, display=None):
        self.name, self.display = name, display

    def GetName(self):
        return self.name

    def GetServerPlayerAttributes(self):
        return {"RS_displayName": self.display} if self.display else {}


def run_name_binding(code, pool, user, side, panels):
    # Execute the actual generated instructions, with AVM1 stack/branch rules.
    stack, pc = [], 0
    name = user.name if isinstance(user, User) else user
    registers = {2: name, 3: side}
    this = {"mTeamPanels": panels}
    class Pregame:
        def GetServerPlayerAttributes(self, requested_name):
            assert isinstance(requested_name, str)
            return user.GetServerPlayerAttributes() if isinstance(user, User) and requested_name == user.name else None
    class Adaptor:
        def GetPreGame(self):
            return Pregame()
    globals_ = {"osdk": {"Adaptor": Adaptor()}}
    def member(obj, key):
        if isinstance(obj, dict):
            return obj.get(key)
        if isinstance(obj, list):
            return obj[key]
        return getattr(obj, key, None)
    def constant(index):
        kind, value = struct.unpack_from(">II", pool, 32 + index * 8)
        assert kind == 1
        return pool[value:pool.index(0, value)].decode("ascii")
    for _ in range(100):
        op = code[pc]
        pc += 1
        if op == 0:
            assert not stack
            return
        if op == 0x56:
            stack.append(this)
        elif op == 0xB9:
            stack.append(registers[code[pc]])
            pc += 1
        elif op in (0xA2, 0xA3, 0xAF, 0xAE):
            count = 2 if op == 0xA3 else 1
            key = constant(int.from_bytes(code[pc:pc + count], "big"))
            pc += count
            stack.append(globals_[key] if op == 0xAE else member(stack.pop(), key) if op == 0xAF else key)
        elif op == 0x4E:
            key, obj = stack.pop(), stack.pop()
            stack.append(member(obj, key))
        elif op == 0x4F:
            value, key, obj = stack.pop(), stack.pop(), stack.pop()
            obj[key] = value
        elif op == 0x4C:
            stack.append(stack[-1])
        elif op == 0x4D:
            stack[-2], stack[-1] = stack[-1], stack[-2]
        elif op == 0x12:
            stack.append(not stack.pop())
        elif op in (0x59, 0x5A):
            stack.append(op - 0x59)
        elif op == 0x52:
            method, obj, argc = stack.pop(), stack.pop(), stack.pop()
            args = [stack.pop() for _ in range(argc)]
            stack.append(getattr(obj, method)(*args))
        elif op == 0x17:
            stack.pop()
        elif op == 0x9D:
            pc = (pc + 3) & ~3
            delta = struct.unpack_from(">i", code, pc)[0]
            pc += 4
            if stack.pop():
                pc += delta
        else:
            raise AssertionError(f"unexpected opcode {op:#x}")
    raise AssertionError("name binding did not terminate")


def literal_references(actions, count):
    refs = {}
    for pc, op in enumerate(actions[:-12]):
        if op not in (0x96, 0x88):
            continue
        header = (pc + 4) & ~3
        n, offset = struct.unpack_from(">II", actions, header)
        if not 0 < n <= count or offset % 4 or offset + n * 4 > len(actions):
            continue
        indices = struct.unpack_from(">" + str(n) + "I", actions, offset)
        if indices[0] + n > count or any(v != indices[0] + i for i, v in enumerate(indices)):
            continue
        for i, value in enumerate(indices):
            at = offset + i * 4
            assert value not in refs or refs[value] == at
            refs[value] = at
    assert set(refs) == set(range(count)), "loader literal sequence has a gap"
    return refs


def constant_values(pool):
    count = struct.unpack_from(">I", pool, 24)[0]
    result = []
    for index in range(count):
        kind, value = struct.unpack_from(">II", pool, 32 + index * 8)
        if kind == 1:
            assert 32 + count * 8 <= value < len(pool)
            value = pool[value:pool.index(0, value)].decode("ascii")
        result.append((kind, value))
    return result


def check_ranked_team_select(game, cache):
    rel = "fe/ion/game/screens/online/gamesetup/versus/nhlteamselectscreen.big"
    original, overlay = entries(game / "_compiled" / rel), entries(cache / "guest" / rel)
    assert original.keys() == overlay.keys()
    for key in original.keys() - {"0", "1"}:
        assert original[key] == overlay[key], (rel, key)
    before, after = unpack(original["0"]), unpack(overlay["0"])
    assert len(before) == len(after)
    old_pool, pool = unpack(original["1"]), unpack(overlay["1"])
    old_values, values = constant_values(old_pool), constant_values(pool)
    assert len(old_values) == 7870 and len(values) == 7864
    # The six removed Push literals are replaced by dictionary opcodes. Every
    # remaining literal keeps its value and position in the loader's sequence.
    expected_values = old_values[:5787] + old_values[5793:]
    expected_values[0xCE] = (1, "RS_displayName")
    expected_values[0xD1] = (1, "txtUserName")
    assert values == expected_values
    refs = literal_references(before, len(old_values))
    literal_references(after, len(values))
    expected = bytearray(before)
    for index in range(5793, len(old_values)):
        struct.pack_into(">I", expected, refs[index], index - 6)
    expected[0x13E9C:0x13ECD] = after[0x13E9C:0x13ECD]
    assert bytes(expected) == after and before != after
    code = after[0x13E9C:0x13ECD]
    panels = [{"txtUserName": {}}, {"txtUserName": {}}]
    fixtures = [(User("LongestName12345", "LongestName12345 [ELO: 1234]"), 0),
                (User("GuestB", "GuestB [ELO: 987]"), 1)]
    for user, side in fixtures:
        run_name_binding(code, pool, user, side, panels)
        assert panels[side]["txtUserName"]["text"] == user.display
        assert user.GetName() == user.name  # Identity remains the real gamertag.
    assert panels[0]["txtUserName"]["text"] != panels[1]["txtUserName"]["text"]
    for user, expected in [(User("Unranked"), "Unranked"),
                           (User("NoRating"), "NoRating"),
                           ("Waiting for opponent", "Waiting for opponent"), ("", "")]:
        run_name_binding(code, pool, user, 0, panels)
        assert panels[0]["txtUserName"]["text"] == expected
    print("PASS:", rel, "both ranked names, plain-name/waiting fallbacks, other entries untouched")
