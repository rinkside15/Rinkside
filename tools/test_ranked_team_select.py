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


class FakeField:
    def __init__(self):
        self.text, self.textColor, self.filters = "", 0xEEEEEE, []


class GlowFilter:
    def __init__(self, color, alpha, blur_x, blur_y, strength, quality):
        self.args = (color, alpha, blur_x, blur_y, strength, quality)


class Group:
    def __init__(self, users):
        self.users = users  # [(name, attributes or None, guest count)]

    def GetUserCount(self):
        return len(self.users)

    def GetUserAtIndex(self, index):
        group = self
        class SessionUser:
            def GetName(self):
                return group.users[index][0]

            def GetGuestCount(self):
                return group.users[index][2]
        return SessionUser()


def run_user_display(code, pool, start, end, groups, local_group):
    """Execute the generated _UpdateUserDisplay body (code[start:end]) with AVM1
    stack/branch rules; a function body ends when control reaches its end."""
    values = constant_values(pool)
    strings = {i: v for i, (k, v) in enumerate(values) if k == 1}
    calls = []
    panels = [{"txtUserName": FakeField()} for _ in groups]
    attributes = {u[0]: u[1] for g in groups for u in g.users if u[1] is not None}
    class Pregame:
        def GetServerPlayerAttributes(self, name):
            assert isinstance(name, str)
            return attributes.get(name)
    class Adaptor:
        def GetPreGame(self):
            return Pregame()
    class Session:
        def GetGroupCount(self):
            return len(groups)
        def GetGroupAtIndex(self, index):
            return groups[index]
        def GetLocalUser(self):
            class Local:
                def GetGroup(self):
                    class LocalGroup:
                        def GetIndexInSession(self):
                            return local_group
                    return LocalGroup()
            return Local()
    class Easo:
        def setAttribute(self, key, value):
            calls.append(("setAttribute", key, value))
    class Global:
        gEaso = Easo()
        def ltxt(self, key):
            return {"OSDK_WAIT_FOR_OPP": "Waiting for opponent"}[key]
    class Screen:
        mSession = Session()
        mTeamPanels = panels
        def _SetGuestVisibility(self, group, visible):
            calls.append(("visible", group, visible))
        def _SetGuestText(self, group, count):
            calls.append(("guests", group, count))
    this, global_ = Screen(), Global()
    scope = {"osdk": {"api": {"Adaptor": Adaptor()}}}
    regs = {1: this, 2: global_}
    def member(obj, key):
        if isinstance(obj, dict):
            return obj.get(key)
        if isinstance(obj, list):
            return obj[key]
        return getattr(obj, key, None)
    def set_member(obj, key, value):
        if isinstance(obj, dict):
            obj[key] = value
        else:
            setattr(obj, key, value)
    def number(value):
        return value if isinstance(value, (int, float)) and not isinstance(value, bool) else int(value)
    def literal(index):
        kind, value = values[index]
        return {3: None, 4: regs.get(value), 5: bool(value), 6: value, 7: value,
                8: strings.get(value)}[kind]
    stack, pc = [], start
    for _ in range(20000):
        if pc == end:
            break
        assert start <= pc < end, f"left the function body at {pc:#x}"
        op = code[pc]
        pc += 1
        # "Apt Data:1:8": no EA dictionary opcodes, values only through Push.
        assert not 0x56 <= op <= 0x5F and not 0x70 <= op <= 0x76 and not 0xA1 <= op <= 0xB9, \
            f"EA opcode {op:#x} at {pc - 1:#x} in a 1:8 archive"
        if False:
            pass
        elif op == 0x96:
            pc = (pc + 3) & ~3
            n, array = struct.unpack_from(">II", code, pc)
            pc += 8
            stack.extend(literal(i) for i in struct.unpack_from(f">{n}I", code, array))
        elif op == 0x87:
            pc = (pc + 3) & ~3
            regs[struct.unpack_from(">I", code, pc)[0]] = stack[-1]
            pc += 4
        elif op in (0x99, 0x9D):
            pc = (pc + 3) & ~3
            delta = struct.unpack_from(">i", code, pc)[0]
            pc += 4
            if op == 0x99 or stack.pop():
                pc += delta
        elif op == 0x4E:
            key, obj = stack.pop(), stack.pop()
            stack.append(member(obj, key))
        elif op == 0x4F:
            value, key, obj = stack.pop(), stack.pop(), stack.pop()
            set_member(obj, key, value)
        elif op == 0x1C:
            stack.append(scope[stack.pop()])
        elif op == 0x52 or op == 0x53:
            name, obj, argc = stack.pop(), stack.pop(), stack.pop()
            args = [stack.pop() for _ in range(argc)]
            stack.append(member(obj, name)(*args) if op == 0x53 else getattr(obj, name)(*args))
        elif op == 0x42:
            stack.append([stack.pop() for _ in range(stack.pop())])
        elif op == 0x4C:
            stack.append(stack[-1])
        elif op == 0x12:
            stack.append(not stack.pop())
        elif op == 0x17:
            stack.pop()
        elif op == 0x48:
            b, a = stack.pop(), stack.pop()
            stack.append(a < b)
        elif op == 0x49:
            b, a = stack.pop(), stack.pop()
            stack.append(a == b)
        elif op == 0x47:
            b, a = stack.pop(), stack.pop()
            stack.append(a + b)
        elif op == 0x0B:
            b, a = stack.pop(), stack.pop()
            stack.append(number(a) - number(b))
        elif op == 0x50:
            stack.append(stack.pop() + 1)
        else:
            raise AssertionError(f"unexpected opcode {op:#x} at {pc - 1:#x}")
    else:
        raise AssertionError("user display did not terminate")
    assert not stack, stack
    return panels, calls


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


def check_user_display(code, pool, start, end):
    dev = {"RS_displayName": "Dev1 [PLACEMENT 2/5]", "RS_nameColor": "16730184",
           "RS_nameGlow": "16718362"}
    star = {"RS_displayName": "Star1 [ELO: 1400]", "RS_nameColor": "12752117"}
    # A tagged dev with a guest vs a tagged All-Star.
    panels, calls = run_user_display(code, pool, start, end,
                                     [Group([("Dev1", dev, 1)]), Group([("Star1", star, 0)])], 0)
    left, right = panels[0]["txtUserName"], panels[1]["txtUserName"]
    assert (left.text, left.textColor) == ("Dev1 [PLACEMENT 2/5]", 0xFF4848)
    assert (right.text, right.textColor) == ("Star1 [ELO: 1400]", 0xC294F5)
    assert calls == [("guests", 0, 1), ("visible", 0, True), ("guests", 1, 0), ("visible", 1, True)]
    # Plain names (older server, unranked): the field keeps its color. Two users'
    # guests are totalled; an empty side shows the waiting label.
    panels, calls = run_user_display(code, pool, start, end,
                                     [Group([("Plain", None, 0), ("Guest2", None, 2)]), Group([])], 0)
    field = panels[0]["txtUserName"]
    assert (field.text, field.textColor) == ("Plain", 0xEEEEEE)
    assert panels[1]["txtUserName"].text == "Waiting for opponent"
    assert calls == [("guests", 0, 2), ("visible", 0, True), ("visible", 1, False)]


def check_ranked_team_select(game, cache):
    rel = "fe/ion/game/screens/online/gamesetup/versus/nhlteamselectscreen.big"
    original, overlay = entries(game / "_compiled" / rel), entries(cache / "guest" / rel)
    assert original.keys() == overlay.keys()
    for key in original.keys() - {"0", "1"}:
        assert original[key] == overlay[key], (rel, key)
    before, after = unpack(original["0"]), unpack(overlay["0"])
    assert before.startswith(b"Apt Data:1:8") and len(before) == len(after)
    old_pool, pool = unpack(original["1"]), unpack(overlay["1"])
    old_values, values = constant_values(old_pool), constant_values(pool)
    # _UpdateUserDisplay's 81 literal records (5468..5548) become the rewrite's;
    # every other record keeps its value and its place in the loader's sequence.
    first, old_count = 5468, 81
    new_count = len(values) - (len(old_values) - old_count)
    assert len(old_values) == 7870 and 0 < new_count <= old_count
    shift = old_count - new_count
    expected_values = list(old_values)
    for index, key in ((0xCE, "RS_displayName"), (0x4E, "RS_nameColor"), (0x11A, "textColor")):
        assert old_values[index][0] == 1 and " " in old_values[index][1], old_values[index]
        expected_values[index] = (1, key)
    expected_values[first:first + old_count] = values[first:first + new_count]
    assert values == expected_values
    assert all(kind in (3, 4, 5, 6, 7, 8) for kind, _ in values[first:first + new_count])
    refs = literal_references(before, len(old_values))
    new_refs = literal_references(after, len(values))
    display, display_end = 0x13488, 0x13488 + 0x21C
    assert struct.unpack_from(">I", before, display - 12)[0] == 0x21C
    expected = bytearray(before)
    for index in range(first + old_count, len(old_values)):
        struct.pack_into(">I", expected, refs[index], index - shift)
    arrays = refs[first]
    for i in range(new_count):  # the rewrite's Push arrays reuse the original block
        assert new_refs[first + i] == arrays + 4 * i
        struct.pack_into(">I", expected, arrays + 4 * i, first + i)
    expected[display:display_end] = after[display:display_end]
    assert bytes(expected) == after and before != after
    check_user_display(after, pool, display, display_end)
    print("PASS:", rel, "1:8-only rewrite: labels, rank/role colors, waiting/guest flow, other entries untouched")