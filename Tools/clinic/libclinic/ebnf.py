from typing import List, Dict, Tuple, Generator, Any
from pathlib import Path
import re

def dprint(*args, **kwargs):
    if False:
        print(*args, **kwargs)

class ParseState:
    text: str
    rover: int
    line: int
    linestart: int

    _idpattern = re.compile(r'[a-zA-Z][a-zA-Z0-9_]*')

    def __init__(self, text:str):
        self.text = text
        self.rover = 0
        self.line = 1
        self.linestart = 0
        self.unwindchain = None

    @property
    def ch(self) -> str:
        return self.text[self.rover:self.rover+1]

    @property
    def tail(self) -> str:
        return self.text[self.rover:]

    def syntaxerror(self, message:str):
        raise SyntaxError(f'[{self.line}:{self.rover - self.linestart+1}] {message}')

    def consume(self, l:int):
        assert(l >= 0)
        assert(self.rover+l <= len(self.text))
        for i in range(self.rover, self.rover+l):
            ch = self.text[i]
            if ch == '\n':
                self.line += 1
                self.linestart = i+1
        self.rover += l

    def skipchar(self, cond):
        while cond(self):
            self.consume(1)

    def skipspace(self):
        return self.skipchar(lambda ps:ps.ch.isspace())

    def skiptospace(self):
        return self.skipchar(lambda ps:not ps.ch.isspace())

    def expectstring(self, s):
        if not self.tail.startswith(s):
            self.syntaxerror(f"Expecting '{s}'")
        self.consume(len(s))

    def expectchar(self, cond, description):
        if not cond(self.ch):
            self.syntaxerror(f"Expecting {description}")
        self.consume(1)

    def rdchar(self, cond):
        oldrover = self.rover
        self.skipchar(cond)
        return self.text[oldrover:self.rover]

    def rdidentifier(self):
        idm = self._idpattern.match(self.tail)
        if not idm:
            self.syntaxerror(f"Expecting identifier")
        self.consume(len(idm.group(0)))
        return idm.group(0)

class UnwindPoint:
    ps:ParseState
    rover: int
    line: int
    linestart: int
    unwind: bool

    def __init__(self, ps:ParseState):
        self.ps = ps

    def __enter__(self):
        self.next = self.ps.unwindchain
        self.ps.unwindchain = self
        self.rover = self.ps.rover
        self.line = self.ps.line
        self.linestart = self.ps.linestart
        self.unwind = False
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        self.ps.unwindchain = self.next
        if self.unwind or exc_type is SyntaxError:
            self.ps.rover = self.rover
            self.ps.line = self.line
            self.ps.linestart = self.linestart

class Unit:
    symbol: str | None

    def __init__(self, symbol: str | None = None):
        self.symbol = symbol

    # yield candidate matches
    # Each yield of size, symbol, data:
    # size - how much input has been consumed
    # symbol/None - what symbol has been completed
    # data - data for the symbol
    def _check(self, ps:ParseState, indent:str = '') -> 'UnitResult':
        ...

    def _checkrefs(self, units: Dict[str, 'Unit']):
        pass

class UnitResult:
    def __init__(self, up: UnwindPoint, unit:Unit, value, indent):
        self.symbol = unit.symbol
        self.start = up.rover
        self.end = up.ps.rover
        self.value = value
        dprint(f'{indent}<- {unit.symbol if unit.symbol else '-' } [{up.line}:{up.rover-up.linestart+1}] - [{up.ps.line}:{up.ps.rover-up.ps.linestart+1}] {unit} {value}')

    def __repr__(self) -> str:
        return str(self)

    def __str__(self):
        return f'<{self.symbol if self.symbol else "-"}[{self.start}-{self.end}] {self.value}>'

class UnitResultVisitor:
    def visit_str(self, result, path):
        pass

    def visit_result(self, result, path):
        pass

    def visit(self, result, path):
        if isinstance(result, str):
            self.visit_str(result, path)
        elif isinstance(result, list):
            for item in result:
                self.visit(item, path)
        elif isinstance(result, UnitResult):
            if result.symbol:
                if path:
                    path += '.'
                path += result.symbol
                dprint(path)
            if self.visit_result(result, path) is not True:
                self.visit(result.value, path)

class StringUnit(Unit):
    def __init__(self, s:str, isre:bool, symbol: str | None = None):
        super().__init__(symbol)
        self.s = s
        self.isre = isre
        ms = ''
        if isre:
            ms = s
        else:
            ms = re.escape(s)
        self.m = re.compile(ms)
        self.slen = len(s)

    def _check(self, ps, indent = ''):
        dprint(f'{indent}?str {self.s} against {ps.tail[:8]}')
        with UnwindPoint(ps) as up:
            m = self.m.match(ps.tail)
            if not m:
                ps.syntaxerror(f'Expecting {self}')
            ps.consume(m.end()-m.start())
            return UnitResult(up, self, m.group(0), indent)

    def __str__(self):
        return f"{'r' if self.isre else ''}'{self.s}'"

class OptUnit(Unit):
    unit: Unit
    def __init__(self, unit: Unit, mincount:int, maxcount:int | None, symbol: str | None = None):
        super().__init__(symbol)
        self.unit = unit
        self.mincount = mincount
        self.maxcount = maxcount

    def _check(self, ps, indent = ''):
        count = 0
        seq = []
        with UnwindPoint(ps) as up:
            while self.maxcount is None or count < self.maxcount:
                dprint(f'{indent}?opt [{count}] {self.unit}')
                try:
                    item = self.unit._check(ps, indent+'  ')
                except SyntaxError:
                    break
                seq.append(item)
                count += 1
            if len(seq) < self.mincount:
                ps.syntaxerror(f'Need at least {self.mincount} of [self]')
            return UnitResult(up, self, seq, indent)

    def _checkrefs(self, units: Dict[str, Unit]):
        self.unit._checkrefs(units)

    def __str__(self):
        if self.mincount == 0 and self.maxcount == 1:
            return f'[{self.unit}]'
        elif self.mincount == 0 and self.maxcount is None:
            return f'{{{self.unit}}}'
        else:
            return f'{{{self.unit}}}[{"" if self.mincount is None else self.mincount}:{"" if self.maxcount is None else self.maxcount}]'

class SeqUnit(Unit):
    seq: List[Unit]
    def __init__(self, seq: List[Unit], symbol: str | None = None):
        super().__init__(symbol)
        self.seq = seq

    def _check(self, ps, indent = ''):
        seq = []
        with UnwindPoint(ps) as up:
            for count, unit in enumerate(self.seq):
                dprint(f'{indent}?seq try {unit} [{count}/{len(self.seq)}] against {ps.tail[:8]}')
                item = unit._check(ps, indent+'  ')
                if item.symbol is None:
                    # unnamed things get unwrapped
                    item = item.value
                if isinstance(item, list):
                    # naked lists get unwrapped
                    seq += item
                else:
                    seq.append(item)
            return UnitResult(up, self, seq, indent)

    def _checkrefs(self, units: Dict[str, Unit]):
        for unit in self.seq:
            unit._checkrefs(units)

    def __str__(self):
        return f'[seq {" ".join([str(item) for item in self.seq])}]'

class OrUnit(Unit):
    seq: List[Unit]
    def __init__(self, seq: List[Unit], symbol: str | None = None):
        super().__init__(symbol)
        self.seq = seq

    def _check(self, ps, indent = ''):
        for i, unit in enumerate(self.seq):
            dprint(f'{indent}?or try {unit} [{i+1}/{len(self.seq)}] against {ps.tail[:8]}')
            try:
                with UnwindPoint(ps) as up:
                    item = unit._check(ps, indent+' ')
                    if self.symbol is None:
                        return item
                    else:
                        return UnitResult(up, self, item, indent)
            except SyntaxError:
                pass
        ps.syntaxerror(f'Expecting {self}')

    def _checkrefs(self, units: Dict[str, Unit]):
        for unit in self.seq:
            unit._checkrefs(units)

    def __str__(self):
        return f'[or {" | ".join([str(item) for item in self.seq])}]'

class ExceptionUnit(Unit):
    seq: List[Unit]
    def __init__(self, mustbe:Unit, mustnotbe:Unit, symbol: str | None = None):
        super().__init__(symbol)
        self.mustbe = mustbe
        self.mustnotbe = mustnotbe

    def _check(self, ps, indent = ''):
        dprint(f'{indent}?ex try (must not be) {self.mustnotbe} against {ps.tail[:8]}')
        with UnwindPoint(ps) as up:
            try:
                self.mustnotbe._check(ps, indent+'  ')
            except SyntaxError:
                pass
            else:
                ps.syntaxerror(f'Must not be {self.mustnotbe}')
            up.unwind = True

        dprint(f'{indent}?ex try (must be) {self.mustnotbe} against {ps.tail[:8]}')
        with UnwindPoint(ps) as up:
            item = self.mustbe._check(ps, indent='  ')
            if self.symbol is None:
                return item
            else:
                return UnitResult(up, self, item, indent)

    def _checkrefs(self, units: Dict[str, Unit]):
        self.mustbe._checkrefs(units)
        self.mustnotbe._checkrefs(units)

    def __str__(self):
        return f'[exc {self.mustbe} - {self.mustnotbe}]'

class RefUnit(Unit):
    name: str

    def __init__(self, name: str, symbol: str | None = None):
        super().__init__(symbol)
        self.name = name

    def _check(self, ps, indent = ''):
        dprint(f'{indent}?ref of {self.name} {self.unit.__class__.__name__} {self.unit.symbol} {self.unit}')
        with UnwindPoint(ps) as up:
            item = self.unit._check(ps, indent+'  ')
            if self.symbol is None:
                return item
            else:
                return UnitResult(up, self, item, indent)

    def _checkrefs(self, units: Dict[str, Unit]):
        if self.name not in units:
            raise SyntaxError(f"Reference to missing '{self.name}'")
        self.unit = units[self.name]

    def __str__(self):
        return f'{self.name}'

class AnyCharsUnit(Unit):

    def __init__(self, symbol: str | None = None):
        super().__init__(symbol)

    def _check(self, ps, indent = ''):
        for i in range(0, len(ps.text) - ps.rover):
            dprint(f'{indent}anychar {i} {self.symbol} {ps.text[ps.rover:ps.rover+i]}')
            yield i, self.symbol, ps.text[ps.rover:ps.rover+i]

    def __str__(self):
        return f'? any-char ?'

class Builder:

    symbols: Dict[str, Unit]
    specialsequence: Dict[str, type[Unit]]

    def __init__(self) -> None:
        self.symbols = {}
        self.specialsequence = {
            'any-char': AnyCharsUnit,
        }

    def rdterminal(self, ps:ParseState) -> Unit:
        tail = ps.tail
        if tail.startswith("'"):
            quote = "'"
            isre = False
            ps.consume(1)
        elif tail.startswith('"'):
            quote = '"'
            isre = False
            ps.consume(1)
        elif tail.startswith('r"'):
            quote = '"'
            isre = True
            ps.consume(2)
        elif tail.startswith("r'"):
            quote = "'"
            isre = True
            ps.consume(2)
        else:
            ps.syntaxerror("Not an opening quote")
        s = ''
        tail = ps.tail
        while tail:
            if tail.startswith(quote):
                ps.consume(1)
                return StringUnit(s, isre)
            elif tail.startswith('\\'+quote):
                ps.consume(2)
                s += quote
            elif tail.startswith('\\n'):
                ps.consume(2)
                s += '\n'
            elif tail.startswith('\\t'):
                ps.consume(2)
                s += '\t'
            elif tail.startswith('\\r'):
                ps.consume(2)
                s += '\r'
            elif tail.startswith('\\f'):
                ps.consume(2)
                s += '\f'
            elif tail.startswith('\\b'):
                ps.consume(2)
                s += '\b'
            elif tail.startswith('\\\\'):
                ps.consume(2)
                s += '\\'
            else:
                assert(len(tail))
                s += tail[0]
                ps.consume(1)
            tail = ps.tail
        ps.syntaxerror("Unterminated string")

    def rdterm(self, ps:ParseState) -> Unit:
        tail = ps.tail
        if tail.startswith('(/'):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring('/)')
            return OptUnit(alt, 0, 1)
        elif tail.startswith('(:'):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring(':)')
            return OptUnit(alt, 0, None)
        elif tail.startswith('('):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring(')')
            return alt
        elif tail.startswith('['):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring(']')
            return OptUnit(alt, 0, 1)
        elif tail.startswith('{'):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring('}')
            return OptUnit(alt, 0, None)

        try:
            with UnwindPoint(ps):
                return self.rdterminal(ps)
        except SyntaxError:
            pass
        id = ps.rdidentifier()
        return RefUnit(id)

    def rdfactor(self, ps: ParseState) -> Unit:
        term = self.rdterm(ps)
        with UnwindPoint(ps) as up:
            ps.skipspace()
            ch = ps.ch
            if ch == '?':
                ps.consume(1)
                return OptUnit(term, 0, 1)
            elif ch == '*':
                ps.consume(1)
                return OptUnit(term, 0, None)
            elif ch == '+':
                ps.consume(1)
                return OptUnit(term, 1, None)
            elif ch == '-':
                ps.consume(1)
                ps.skipspace()
                term2 = self.rdterm(ps)
                return ExceptionUnit(term, term2)
            up.unwind = True
            return term

    def rdconcatenation(self, ps: ParseState) -> Unit:
        seq = [self.rdfactor(ps)]
        while True:
            try:
                with UnwindPoint(ps):
                    ps.skipspace()
                    if ps.ch == ',':
                        ps.consume(1)
                        ps.skipspace()
                    seq.append(self.rdfactor(ps))
            except SyntaxError:
                if len(seq) == 1:
                    # Sequence of 1 thing can be just that one thing
                    return seq[0]
                else:
                    return SeqUnit(seq)

    def rdalternation(self, ps: ParseState) -> Unit:
        seq = [self.rdconcatenation(ps)]

        while True:
            try:
                with UnwindPoint(ps):
                    ps.skipspace()
                    ps.expectstring('|')
            except SyntaxError:
                if len(seq) == 1:
                    # OrUnit of 1 thing can be just that one thing
                    return seq[0]
                else:
                    return OrUnit(seq)

            ps.skipspace()
            seq.append(self.rdconcatenation(ps))

    def expectrule(self, ps:ParseState):
        id = ps.rdidentifier()
        ps.skipspace()
        ps.expectstring('=')
        ps.skipspace()
        alt = self.rdalternation(ps)
        ps.skipspace()
        ps.expectchar(lambda x:x ==';' or x == '.', "'.' or ';'")
        self.symbols[id] = alt
        alt.symbol = id
        dprint(f'{id} = {alt}')

    def build(self, src: str):
        ps = ParseState(src)
        ps.skipspace()
        while ps.tail:
            ps.skipspace()
            with UnwindPoint(ps):
                self.expectrule(ps)
            ps.skipspace()

        for k, v in self.symbols.items():
            try:
                v._checkrefs(self.symbols)
            except SyntaxError:
                print(f'.. in {k}')
                raise

        return self

    def build_file(self, filename: str | Path):
        with open(filename, 'r') as src:
            srctext = src.read()
        return self.build(srctext)
            
    def parse(self, key:str, src:str):
        ps = ParseState(src)
        return self.symbols[key]._check(ps)

def main():
    filename = 'c.ebnf'
    signame = 'function_definition_signature'

    with open(filename, 'r') as src:
        srctext = src.read()
    b = Builder()
    b.build(srctext)

    test = '''
auto static PyObject *
deque_new(PyTypeObject *type, PyObject *args, PyObject *kwds)
'''
    parsed = b.parse(signame, test.strip())

    class Rebuilder(UnitResultVisitor):
        _isidchar = re.compile('[a-zA-Z0-9_]')

        def __init__(self) -> None:
            self.result = ''
            self.needws = False

        def visit_str(self, result, path):
            if self.needws and self._isidchar.match(result):
                self.result += ' '
            self.result += result
            self.needws = False

        def visit_result(self, result, path):
            if result.symbol == 'w':
                return True
            elif result.symbol == 'kb':
                self.needws = True
                return True

    class FnParameter(UnitResultVisitor):
        def __init__(self, parsed) -> None:
            self.parsed = parsed
            self.name = None
            self.visit(parsed, '')

        def visit_str(self, result, path):
            if path == 'parameter_declaration.declarator.direct_declarator.direct_declarator_head.identifier':
                self.name = result

        def __str__(self):
            return self.name

    class FnDecl(UnitResultVisitor):
        def __init__(self, parsed) -> None:
            self.parsed = parsed
            self.params = []
            self.name = None
            self.visit(parsed, '')

        def visit_str(self, result, path):
            if path == 'function_definition_signature.declarator.direct_declarator.direct_declarator_head.identifier':
                self.name = result

        def visit_result(self, result, path):
            if path == 'function_definition_signature.declarator.direct_declarator.direct_declarator_tail.parameter_type_list.parameter_list.parameter_declaration':
                self.params.append(FnParameter(result))
                return True

        def __str__(self):
            return f'{self.name}({", ".join([str(item) for item in self.params])})'

    r = Rebuilder()
    r.visit(parsed, '')
    print(r.result)
    d = FnDecl(parsed)
    print(d)

# main()
