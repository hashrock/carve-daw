#!/usr/bin/env python3
"""Fails on a local variable or parameter named like a data member of the
class whose method declares it: the class's own, any base class's (JUCE's
included, private ones too), or an enclosing class's.

    scripts/check-shadow.py              sources changed since origin/main
    scripts/check-shadow.py <base>       ... since <base>
    scripts/check-shadow.py --all        every source in the build
    scripts/check-shadow.py -- <file>... the files named

    CARVE_TIDY_BUILD_DIR=<dir>   the build directory to read (default: build)
    CARVE_TIDY_JOBS=<n>          files parsed at once (default: 8)

GCC's -Wshadow and MSVC's C4458 make these errors on Linux and Windows
(-Werror=shadow in CMakeLists.txt), but AppleClang's -Wshadow only looks at
the class's own members, so a Mac build passes and CI fails later. GCC
counts every base's members, private ones too; MSVC also counts the members
of the class a nested class sits in. This takes the union of the two.
A lambda in a method counts as the method. Only data members count, as
with GCC (a local named like a member function is fine).

It parses with libclang (Homebrew's llvm on the Mac, python3-clang on
Linux); without it, it says so and passes.
"""

import glob
import os
import re
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor

import compile_sources as cs

NAME = "check-shadow"


# libclang needs clang's own headers (stdarg.h and the like), which it looks
# for next to the clang it came with; Homebrew's doesn't find them alone.
RESOURCE_ARGS = []


def import_cindex():
    try:
        from clang import cindex
        return cindex
    except ImportError:
        pass
    for prefix in ("/opt/homebrew/opt/llvm", "/usr/local/opt/llvm"):
        lib = os.path.join(prefix, "lib")
        for site in sorted(glob.glob(os.path.join(lib, "python3*", "site-packages")), reverse=True):
            if os.path.isdir(os.path.join(site, "clang")):
                sys.path.insert(0, site)
                from clang import cindex
                cindex.Config.set_library_path(lib)
                clang = os.path.join(prefix, "bin", "clang")
                if os.access(clang, os.X_OK):
                    resource = subprocess.run([clang, "-print-resource-dir"], capture_output=True,
                                              text=True).stdout.strip()
                    if resource:
                        RESOURCE_ARGS.extend(["-resource-dir", resource])
                return cindex
    return None


cindex = import_cindex()


def class_members(cls, memo):
    """Data member names of a class and all its bases, by USR."""
    usr = cls.get_usr() or cls.displayname
    if usr in memo:
        return memo[usr]
    memo[usr] = set()
    names = set()
    t = cls.type
    for field in t.get_fields():
        names.add(field.spelling)
    definition = cls.get_definition() or cls
    for child in definition.get_children():
        if child.kind == cindex.CursorKind.VAR_DECL:      # static data members
            names.add(child.spelling)
    for base in t.get_bases():
        decl = base.type.get_canonical().get_declaration()
        if decl.kind != cindex.CursorKind.NO_DECL_FOUND:
            names |= class_members(decl.get_definition() or decl, memo)
    memo[usr] = names
    return names


CLASS_KINDS = None
METHOD_KINDS = None


def enclosing_members(cls, memo):
    """The members of each class the class is nested in."""
    names = set()
    cls = cls.semantic_parent
    while cls is not None and cls.kind in CLASS_KINDS:
        names |= class_members(cls.get_definition() or cls, memo)
        cls = cls.semantic_parent
    return names


NONE = (frozenset(), frozenset())


def check(source):
    directory, args = COMPILES[source]
    args = cs.without_pch(args)[1:] + cs.sdk_args() + RESOURCE_ARGS
    index = cindex.Index.create()
    tu = index.parse(source, args=args + ["-working-directory", directory])
    fatal = [d for d in tu.diagnostics if d.severity >= cindex.Diagnostic.Fatal]
    if fatal:
        return source, [], [str(d) for d in fatal[:3]]

    memo, findings = {}, []
    k = cindex.CursorKind

    def counted(cursor):
        f = cursor.location.file
        if f is None:
            return False
        path = os.path.realpath(f.name)
        return cs.ours(path) and (WANTED is None or path in WANTED)

    def members_for(method):
        # (what a parameter may not be named, what a local may not be
        # named). GCC: the class's members and every base's, in a
        # non-static method (a static one has no `this` to shadow). MSVC
        # adds those of the classes it is nested in -- but not for a
        # constructor's parameters, which it lets through (a nested
        # Content (EffectTarget& target) builds on Windows).
        if method.is_static_method():
            return NONE
        cls = method.semantic_parent
        if cls is None or cls.kind not in CLASS_KINDS:
            return NONE
        own = class_members(cls.get_definition() or cls, memo)
        outer = own | enclosing_members(cls, memo)
        return (own if method.kind == k.CONSTRUCTOR else outer), outer

    def walk(cursor, members):
        for child in cursor.get_children():
            kind = child.kind
            if kind in METHOD_KINDS:
                if child.is_definition():
                    walk(child, members_for(child))
                continue
            if kind == k.FUNCTION_DECL:
                walk(child, NONE)
                continue
            if kind in CLASS_KINDS:
                walk(child, NONE)
                continue
            if kind in (k.VAR_DECL, k.PARM_DECL):
                names = members[1] if kind == k.VAR_DECL else members[0]
                if child.spelling in names and counted(child):
                    loc = child.location
                    findings.append((os.path.realpath(loc.file.name), loc.line, loc.column,
                                     child.spelling))
            walk(child, members)

    def top(cursor):
        for child in cursor.get_children():
            f = child.location.file
            if f is None or not cs.ours(os.path.realpath(f.name)):
                continue
            if child.kind == k.NAMESPACE:
                top(child)
            elif child.kind in CLASS_KINDS:
                walk(child, NONE)
            elif child.kind in METHOD_KINDS and child.is_definition():
                walk(child, members_for(child))
            elif child.kind == k.FUNCTION_DECL:
                walk(child, NONE)

    top(tu.cursor)
    return source, [f for f in findings if not silenced(tu, f[0], f[1])], []


PRAGMA = re.compile(r'^\s*#\s*pragma\s+(?:GCC|clang)\s+diagnostic\s+(push|pop|ignored\s+"-Wshadow")')


def silenced(tu, path, line):
    """Whether `#pragma GCC diagnostic ignored "-Wshadow"` is in force at
    path:line, as it is around a ported header that its includers wrap in
    one (CtdDecoder.h): followed from the source down the chain of includes
    that reached the file, a push/pop at a time."""
    if not hasattr(tu, "_carve_includes"):
        tu._carve_includes = {}
        for inc in tu.get_includes():
            included = os.path.realpath(inc.include.name)
            tu._carve_includes.setdefault(included, (os.path.realpath(inc.location.file.name),
                                                     inc.location.line))
    chain, here = [(path, line)], path
    while here in tu._carve_includes and len(chain) < 64:
        here, at = tu._carve_includes[here]
        chain.append((here, at))
    quiet, stack = False, []
    for file, upto in reversed(chain):
        try:
            lines = open(file, errors="replace").read().split("\n")[:upto - 1]
        except OSError:
            continue
        for text in lines:
            m = PRAGMA.match(text)
            if not m:
                continue
            if m.group(1) == "push":
                stack.append(quiet)
            elif m.group(1) == "pop":
                quiet = stack.pop() if stack else False
            else:
                quiet = True
    return quiet


def init(compiles, wanted, resource_args, library):
    # The workers are spawned: they import this file again, but with the
    # parent's sys.path, so they find the bindings without the lookup that
    # sets the library and the resource directory. Hand both over.
    global COMPILES, WANTED, CLASS_KINDS, METHOD_KINDS
    COMPILES, WANTED = compiles, wanted
    RESOURCE_ARGS[:] = resource_args
    if library and not cindex.Config.loaded:
        cindex.Config.set_library_path(library)
    k = cindex.CursorKind
    CLASS_KINDS = {k.CLASS_DECL, k.STRUCT_DECL, k.CLASS_TEMPLATE, k.UNION_DECL,
                   k.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION}
    METHOD_KINDS = {k.CXX_METHOD, k.CONSTRUCTOR, k.DESTRUCTOR, k.CONVERSION_FUNCTION,
                    k.FUNCTION_TEMPLATE}


def main():
    if cindex is None:
        print(f"{NAME}: libclang's Python bindings not found; skipping.", file=sys.stderr)
        print(f"{NAME}: install them with 'brew install llvm' or 'apt install python3-clang'.",
              file=sys.stderr)
        return 0
    mode, base, files = cs.parse_args(sys.argv[1:], __doc__)
    build_dir = os.environ.get("CARVE_TIDY_BUILD_DIR", "build")
    compiles = cs.load_database(os.path.join(cs.ROOT, build_dir))
    sources, wanted = cs.choose(compiles, mode, base, files, NAME)
    if not sources:
        print(f"{NAME}: no changed sources to check.")
        return 0
    jobs = int(os.environ.get("CARVE_TIDY_JOBS", "8"))
    print(f"{NAME}: {len(sources)} file(s), {jobs} at a time")

    seen, broken = set(), []
    with ProcessPoolExecutor(jobs, initializer=init, initargs=(compiles, wanted, RESOURCE_ARGS,
                                                                    cindex.Config.library_path)) as pool:
        for source, findings, fatal in pool.map(check, sources):
            if fatal:
                broken.append((source, fatal))
            seen.update(findings)
    report = sorted(seen)
    for path, line, col, name in report:
        print(f"{os.path.relpath(path, cs.ROOT)}:{line}:{col}: '{name}' is also the name of a member "
              "of this class, a base class or an enclosing class (GCC -Wshadow, MSVC C4458)")
    for source, fatal in broken:
        print(f"{NAME}: could not parse {os.path.relpath(source, cs.ROOT)}:", file=sys.stderr)
        for d in fatal:
            print(f"  {d}", file=sys.stderr)
    if broken:
        print(f"{NAME}: {len(broken)} file(s) could not be read. A missing generated header means "
              "the build has not made it yet: cmake --build build --parallel 8", file=sys.stderr)
    if report:
        print(f"{NAME}: {len(report)} finding(s); rename the local.", file=sys.stderr)
    if report or broken:
        return 1
    print(f"{NAME}: {len(sources)} file(s) clean.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
