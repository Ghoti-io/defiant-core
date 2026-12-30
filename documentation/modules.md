# Modules

A module is installed once for the whole installation and enabled per
tenant. The installation record belongs to the kernel. A tenant's enabled
set is a changeset, and enabling or disabling is high risk. The
confirmation is the module name. Two names are sorted and joined with a
newline.

## Relationships

`requires` refuses the enable when the named module is not installed, or
not in the tenant's enabled set after this changeset. `enhances` enables
anyway. When the enhanced module is not installed the host reports exactly:

```
Module example enhances missing, which is not installed.
```

The name and the target are the ones in the manifest.

## Template contributions

A module can add variables to a template kind's contract with
`gdefcore_module_contribute()`: a name `<module>.<name>`, a type (`text`,
`markup`, `number` or `value`), a lazy provider (a `value_provider` for a
`value`) and a `principal_free` flag. The
registration is code held by the host. A contribution is in force for a tenant
while the module is enabled, and is ordered against other modules' as hooks
are (before and after, then weight, then module name). Disabling the module
ends it. templates.md has the rest.

## Declared tables

A manifest can declare ten tables (and grants, below) besides its hooks, services and permissions:
**routes**, **menu links**, **settings**, **template variables**, **contributors**, **widget types**, **assets**, **region descriptors**, **Tang types** and **language methods**. They are
members of `GDEFCORE_Module_Manifest`; a table a module does not use is NULL
with a count of 0. The manifest and every entry have a `size` member that must
be `sizeof` of its struct: any other size refuses the install, and the error
names the struct and both sizes.

| Table | Entry | What it says |
| --- | --- | --- |
| routes | `GDEFCORE_Module_Route` | machine name, path pattern with named segments, weight, after, permission, title, kind (page, tab or action), parent, default flag, admin flag, handler |
| menu links | `GDEFCORE_Module_Link` | machine name, menu name, label, target route, weight, parent link, link kind |
| settings | `GDEFCORE_Module_Setting` | machine name, type (`text`, `number`, `boolean`), default (as text), label, description, environment-local flag, group, bounds (a number's minimum and maximum), a text's length limit, secret flag |
| template variables | `GDEFCORE_Module_Variable` | template kind, name, type (`text`, `markup`, `number`, `value`), description, provider, principal-free flag |
| contributors | `GDEFCORE_Module_Contributor` | machine name, what it contributes (a kind such as `layout`), path pattern, exact flag, weight, handler |
| widget types | `GDEFCORE_Module_Widget` | machine name, template kind, default template, the permission its source needs, description, provider |
| assets | `GDEFCORE_Module_Asset` | file name, kind (stylesheet, script, image, font), media type (images and fonts), the bytes. assets.md |
| region descriptors | `GDEFCORE_Module_Region` | region name, label, description: what an editor calls a region the module's widgets or templates use (layouts.md, *Region descriptors*) |
| Tang types | `GDEFCORE_Module_Type` | a lang-tang `GLTANG_TypeDescriptor`: a value type the module's code makes and its templates use (*Tang types*, below) |
| language methods | `GDEFCORE_Module_Language_Method` | machine name, label, description, handler: a way of choosing a visitor's language (entities.md) |

This is declaration only: what a setting is worth, and how it is stored and
edited, is settings.md; the menu is menus.md.

**Names.** Every machine name is `<module>.<name>` (AD-35), lowercase letters,
digits, `.`, `_` and `-`, at most 128 bytes. A template variable is
`<module>.<name>` as for `gdefcore_module_contribute()` (a hyphen of the module
is spelled `_`, and there is no further dot). A name outside the module's prefix
is an error that names the module and the entry. A name declared twice is an
error too. Because every name is under its module's prefix, two modules cannot
declare one name; the clash that can happen across modules is a second default
tab for one parent, and a route already in the table that receives them.

**Handlers and providers are services.** A route names its handler, a
variable its provider, a contributor its function and a widget type its
provider, by the name of a service the same module declares in its
`services`. The service's table is a `GDEFCORE_Module_Route_Handler`
(version `GDEFCORE_MODULE_ROUTE_HANDLER_VERSION`) holding a
`GDEFCORE_Route_Call_Fn` and the route's data pointer, or a
`GDEFCORE_Module_Variable_Provider` (version
`GDEFCORE_MODULE_VARIABLE_PROVIDER_VERSION`) holding a
`GDEFCORE_Contribution_Fn` and its state, or for a `value` variable a
`GDEFCORE_Module_Value_Provider` (version
`GDEFCORE_MODULE_VALUE_PROVIDER_VERSION`) holding a `GDEFCORE_Value_Fn`; a `GDEFCORE_Module_Contributor_Handler`
(version `GDEFCORE_MODULE_CONTRIBUTOR_HANDLER_VERSION`) holding a
`GDEFCORE_Contributor_Fn`, or a `GDEFCORE_Module_Widget_Provider` (version
`GDEFCORE_MODULE_WIDGET_PROVIDER_VERSION`) holding a `GDEFCORE_Widget_Fn`.
A native library and a guest declare
them the same way, and the host reads them from the same copy of the manifest
`gdefcore_module_service()` reads. The service has to be the declaring
module's own: a service of another module under the name is not it. A missing
service, another version, or a table without the function is an error naming
the route or the variable.

**Language prefixes.** Apply refuses to enable a module whose route begins with
a declared language's path prefix (settings.md, `core.language_prefixes`), and
the refusal names both: `/fr/...` could not mean the two. Disabling or updating
a module is never refused for it; after an update the prefix shadows the route.

**Validation.** `gdefcore_module_enable()` checks the module's own tables by
themselves, and stages nothing when they are wrong (a name outside the prefix,
a malformed field, a handler that is not the module's own, a title that is not
UTF-8, a pattern the route table would refuse, a second default tab among its
own routes). The references that leave the module (a tab's parent route, a menu
link's route and parent link, a default tab against another module's) are
judged at apply, against the site the whole changeset leaves, because the
changeset may enable the other module too, in any order, and may disable one
that the first still needs. `gdefcore_changeset_apply()` refuses the changeset
with the module, the entry and the reason in `gdefcore_changeset_refusal()`.
The checks are: an orphan tab; two default tabs for one parent; a menu link
whose route, parent link or menu does not match, or that is its own ancestor; a
setting whose default is not a valid value of its type; a template variable for
a kind that does not exist (the kind is read from the store); and a name a
kind's base already has. The route rules are the route table's own: the
declared routes are added to a scratch table for the check.

**Order.** The enumerations list the enabled modules in AD-10 order: a
subscription's `before` and `after` against another enabled module put the two
in that order; the module name, as raw bytes, decides among the rest.
Registration order never does, and neither does the order modules were
installed or enabled in. Hook orders are decided one hook at a time, so two
hooks may ask for opposite orders; the declarations take one order for all of
them, and where the relationships loop the lowest name among the modules left
goes first. Within a module each table is in machine-name order (template
variables by kind, then name). Enabling a module twice, or disabling and
enabling it, leaves the same enumerations.

**Enumeration.** `gdefcore_module_routes()`, `_links()`, `_settings()`,
`_variables()`, `_contributors()`, `_widgets()` and `_types()` return what the modules enabled for a tenant declared, in that
order. A changeset passed as the projection shows the site it would leave. The
routes come as `GDEFCORE_Route_Spec`s with the handler resolved, ready for
`gdefcore_route_add_spec()`; `gdefcore_module_add_routes()` adds them all to a
`GDEFCORE_Routes`, a tab after its parent, and then the contributors
(`gdefcore_routes_add_contributor()`). The variables are the records
`gdefcore_module_contributions()` returns for their kind, so a template's
contract includes them while the module is enabled. A module that is
quarantined declares nothing.

**Limits.** At most 64 routes, 64 links, 64 settings, 32 variables, 32
contributors, 32 widget types, 32 Tang types and 8 language methods per manifest, and 16 services (it was 4: a module with a handler, a provider and a
service of its own needs more). A string past 64 KiB, or a table with a count
and no data, is refused when the module is installed. The other limits are
checked when the module is enabled: 128 bytes for a machine name, 256 for a
label or title or permission, 2048 for a path, 1024 for a description or a
default value.

## Language methods

A language method's `handler` names a service of version
`GDEFCORE_MODULE_LANGUAGE_HANDLER_VERSION` whose table is a
`GDEFCORE_Language_Method` (negotiate.h): `size`, `detect`, the optional `link`
and `user` are read from it, and the name, label and description from the
manifest entry. While the module is enabled the method may be listed in
`core.language_methods`; nothing lists it until somebody does, and a listed
method of a module that is not enabled is passed over. Disabling and updating
the module always succeed. What is rendered and cached under a module method
that writes links is keyed by the method's name and the module's
`schema_version`, so a module that changes what its links say raises it. A
module named `core` or `host` declares none.

## Tang types

A module can give its templates values of its own: an account with a name and
a `can()` method, a collection a template loops over, an amount of money that
adds to a number. Each is a lang-tang custom type, declared in the manifest's
`types` table as a `GDEFCORE_Module_Type` holding a `GLTANG_TypeDescriptor`
(lang-tang's `type.h` describes the descriptor and every operation it can
implement). The module's code makes the values; a template only reads them.

- **Name.** `<module>_<name>`, the module's name with a hyphen spelled `_`
  (lang-tang names are letters, digits and underscores), so two modules
  cannot claim one name by accident. Modules `a-b` and `a` can both spell
  `a_b_x`; two enabled modules declaring one name and version are refused,
  naming both.
- **`header.flags` has `GRCORE_HOST_TYPE_THREAD_SAFE`.** Required: a page is rendered on any thread, and a
  registry holding a type that is not thread-safe binds to one context.
- **lang-tang judges the descriptor.** Its size, name, slot and byte counts,
  copy semantics, weak slots and continuations are lang-tang's rules, applied
  by `gltang_type_registry_add()` when the module is installed. A descriptor
  it refuses is reported at enable, as every other malformed entry is:
  `Module m: Tang type 2 is refused by lang-tang: ...`.

The descriptor is copied when the module is installed, into a registry of the
module's own, which lives while the module does. Every render attaches the
registries of the modules enabled for its tenant
(`gltang_execution_attach_types()`), so a type is available to a page exactly
while its module is enabled, and `gdefcore_module_types()` lists them in the
same order as the other enumerations, with lang-tang's handle on each. A host
that runs a lang-tang execution of its own over a module's values attaches the
same registries, from `gdefcore_module_type_registries()`.

**Values reach a template as `value` variables.** A template variable of type
`value` names a service holding a `GDEFCORE_Module_Value_Provider`. Its
`GDEFCORE_Value_Fn` is given the request and the lang-tang call, and answers
with any handle (`gltang_call_return_handle()`): an instance of one of the
module's types, an array of them, a bound native. A provider that fails, or
answers nothing, gives the template null. It is lazy and marks the request
principal-dependent unless the variable is `principal_free`, as a scalar
variable does.

**Finding a type while rendering.** The code that makes a value looks its type
up with lang-tang's `gltang_call_find_type(call, name, version)`, which
searches the registries attached to the execution the call belongs to: in a
render, those of the modules enabled for its tenant.

A module's types render identically interpreted and compiled: each operation
lang-tang's compiled code makes on a host-defined value is dispatched to the
same callbacks, and reading a variable or calling a method a type answers as
a bound native (`account.can("edit")`) is made from compiled code too.

## Grants

A manifest can declare **grants** (`GDEFCORE_Module_Grant`, appended after the
template variables): the label of a permission, its type, its field (or none),
and a condition (conditions.md). While the module is enabled, every principal
whose request meets the condition holds the permission, with or without a role.
Nothing denies: a grant only adds. access.md has how that is decided, shown and
rated.

- **Which permission.** The module's own (a label in its `perms`) or one the
  kernel declared (module `core`). A label another module declares is refused
  when the module is enabled, and the host's error names both modules and the
  label, whether the other module is enabled or only installed. A label nobody
  declares is refused too. The type must be the permission's type and the field
  its field, or the grant is refused.
- **The condition** is parsed and checked against the type when the module is
  enabled (an unknown field, a personal field, a `related` of a relation that is
  not declared, a type that is
  not defined, text that is not a condition, are all refused), and the enable
  stages nothing. It is not narrowed by the integer condition the permission
  was declared with.
- **Confirmation.** Enabling adds one line per grant to the confirmation: what
  it grants, how broad it is (low, medium or high risk) and the condition in
  English. Enabling is already high risk; the lines are what makes the grants
  seen. A wrong confirmation writes nothing.
- **Enumeration.** `gdefcore_module_grants()` returns the grants of the enabled
  modules, as the other enumerations do (AD-10 order, a projection shows the
  site a changeset would leave). Access reads this, so a disabled module
  grants nothing at once.
- **Limits.** At most 16 grants per manifest (`GDEFCORE_MODULE_GRANTS_MAX`).
  An empty permission, type or condition is refused when the module is
  installed. A manifest built before grants existed declares none.

## Access callbacks

A manifest can register **access callbacks** (`GDEFCORE_Module_Callback`,
appended after the upcasters): a name, a scope (`GDEFCORE_CALLBACK_FIELD` or
`_OPERATION`), the permission it grants with its type and field, the service
that carries the function (`GDEFCORE_Module_Access_Callback`, at
`GDEFCORE_MODULE_ACCESS_CALLBACK_VERSION`), the fuel and timeout of a call,
its cacheability (`GDEFCORE_CALLBACK_CACHE_TOKEN`, `_TTL` with
`ttl_seconds`, or `_NONE`) and, for a field, `GDEFCORE_CALLBACK_LOCKED`.
access.md has how a callback is asked, bounded and shown.

- **At install** the shape is checked, in words: row scope
  (`GDEFCORE_CALLBACK_ROW`) is refused, a field scope names a field and an
  operation none, the fuel, timeout and time to live are within their limits,
  the flag is locked or none, the name is `[a-z][a-z0-9_]*` and unique in the
  module, and the service resolves to a function.
- **At enable** the permission is judged as a grant's is (the module's own or
  the kernel's, on its type and field), a field callback's permission names
  the field, and an operation callback's action is not a row action. A
  refusal names the module, the callback and why, and stages nothing.
- **Confirmation.** Enabling adds one line per callback: `Module <m> decides
  <permission> per entity with its callback <name> (<scope> scope, high
  risk): its breadth cannot be judged.`
- **Enumeration.** `gdefcore_module_callbacks()` returns the callbacks of the
  enabled modules; `gdefcore_module_field_governed()` says whether one governs
  a field. A disabled module's callbacks grant nothing and govern nothing.
- **Limits.** At most 16 callbacks per manifest
  (`GDEFCORE_MODULE_CALLBACKS_MAX`).

## Relations

A manifest can declare **relations** (`GDEFCORE_Module_Relation`, appended after
the grants): a typed link between entities, in the module's own namespace
(`blog.group-editor`), with one to four columns. Each column is an entity (a
public id, optionally of one of up to eight stated types), a text, or an integer
(`GDEFCORE_RELATION_ENTITY`, `_TEXT`, `_INTEGER`). A condition tests membership
with `(related "blog.group-editor" (principal field.group))` (conditions.md).

- **Names.** `<module>.<name>` as for any declared name; a column is
  `[a-z][a-z0-9_]*` and at most 32 bytes; two columns of one relation do not
  share a name; a type is named only by an entity column. A relation with no
  column, more than four, or a column of an unknown kind is refused when the
  module is installed or enabled.
- **Types.** Each type an entity column names must be defined when the module
  is enabled, or be in the module's own namespace (which the module defines
  when it runs; a name there that is never defined matches nothing). The
  enable stages nothing when one is not. A column that names none holds any
  id, a principal's included, and a view cannot follow it.
- **Values.** `gdefcore_relation_add()` refuses a value of a column with types
  that is not the id of a record or reserved id of a listed type. That is the
  only time it is checked: a reserved id removed or retyped later, or while the
  row is being added, is not caught.
  `gdefcore_relation_remove()` checks none, so a row that no longer fits can
  be removed. A module update is never refused over the rows it has.
- **Enumeration.** `gdefcore_module_relations()` returns the relations of the
  enabled modules (AD-10 order, then name; a projection shows the site a
  changeset would leave). Conditions are judged against this, so a disabled
  module's relation takes every decision that rested on it out at once, in the
  same changeset. The rows stay and come back with the module.
- **Rows** are entities of the kernel type `core.relation_row`, one per row,
  written by the owning module through `gdefcore_relation_add()` and
  `gdefcore_relation_remove()` (relation.h). A row counts only while it is
  published: one saved unpublished, or unpublished since, grants nothing, and
  adding it again publishes it. They are business data (SPEC
  decision 6): an entity column holds a public id and keeps holding it when
  the person it names is erased. **The owning-module rule:** the call names the
  module; the relation must be one that module declares and has enabled. A
  module that names another module is refused. There is no ambient "current
  module" in a C call, so the name is a claim the call checks against the
  declaration, and the path that reaches the module's code is what keeps a
  module from using another's name (SPEC decision 7). The row type declares an
  index over each pair of a relation's columns, when a row of it is added, so a
  rule that ties two columns at once does not read every row that has one of
  the two values. The row type is one for every relation, so its indexes are
  the union of theirs, up to 24 (six pairs of four columns, each column a text
  or a number). Every one is written with every row of every relation and
  takes storage for every row, whichever relation asked for it. A relation's
  rows are not
  read by any call; the evaluator and the list compiler read them as the
  system, only the declared columns of a declared, enabled relation.
- **Version.** Each relation has a counter that every change to its rows bumps,
  in the changeset that changes them, so a render key's `reads:` digest moves
  with them.
- **Limits.** At most 16 relations per manifest
  (`GDEFCORE_MODULE_RELATIONS_MAX`), four columns each. A manifest built before
  relations existed declares none.

## Named paths and filters

A view definition (`viewdef.h`, see [views](views.md)) reaches values by
paths. A module may declare paths and conditions of its own for definitions to
use, in `GDEFCORE_Module_Manifest::paths` and `filters`.

A **named path** (`GDEFCORE_Module_Path`) is called `<module>.<name>` and
written `{module.name}` in a path. It names the type it starts at and one to
`GDEFCORE_MODULE_PATH_HOPS_MAX` hops, each one of:

- `GDEFCORE_HOP_FIELD`: through a reference field, which may be inside groups;
- `GDEFCORE_HOP_REVERSE`: to the records of `type` whose `field` points here;
- `GDEFCORE_HOP_RELATION`: across one of the module's own relations, from the
  entity column `near` to the entity column `far`, keeping the rows whose
  other columns hold the constants in `where`.

A hop may carry a condition on the record it reaches. The condition takes no
argument and uses no named path, and a path holds no named path.

A **named filter** (`GDEFCORE_Module_Filter`) is a condition over one type
with typed parameters written `$name`, each of which the condition uses. A
definition that names it binds every parameter to one of its arguments or to a
constant.

Paths may also be given by a **provider**: the service named by
`path_provider`, whose table is a `GDEFCORE_Module_Path_Provider` of version
`GDEFCORE_MODULE_PATH_PROVIDER_VERSION`. `get` answers one name; `each` lists
them, and `gdefcore_module_paths_each()` asks every enabled module's for
whoever offers paths to choose from. What a provider answers is checked like a declaration every time a
definition is resolved.

Enabling a module refuses a path or filter that does not hold against the site
as the enable would leave it. What rests on a type of the module's own
namespace that is not defined yet is checked when a definition is resolved.
Disabling or updating a module is never refused for a stored view: a view that
used what is gone is refused when it is next resolved.

## Stored-data schema versions

Every component that stores data, core and each module, has a stored-data
schema version (AD-15): an integer, 1 for its first shape and one more for
each later one, never a semver. A manifest must say its module's
(`schema_version`): 0, and a manifest too short to hold the member, are
refused at install, in words. Core's is `GDEFCORE_SCHEMA_VERSION`, 1.
`gdefcore_module_schema` answers either; the install record keeps a module's,
so a quarantined module, which is not called, still answers it.

**Stamps.** Every revision, draft and record a component writes carries its
schema stamp, `<component>/<version>` (defiant-storage model.h): records are
core's (`core/1`); an entity is the data of the module its type's namespace
names when that module is installed or the tenant holds its data, and core's
otherwise (`core.*`, `site.*`, and any other namespace). History keeps every
stamp, through export, import and migration. A revert copies a past
revision's trees, so it is stamped as they were written.

**Where the data stands.** Per tenant, the record `core.schema` of each
component (`GDEFCORE_SCHEMA_TYPE`, keyed by its name, text the version)
says the version its current data is at. A component's first write records
the installed version; an enable records it when the tenant has none; a
disable leaves it. `core.module.enabled` is an empty record per enabled
module. A write of a component whose data is at an older version than the
one installed is refused with `GDEFCORE_ERR_MAINTENANCE` and writes nothing;
at a newer one, `GDEFCORE_ERR_UNSUPPORTED`. `gdefcore_schema_status` says the
same for a tenant, in words, for a maintenance response (AD-15).

**Steps and upcasters.** A manifest declares forward steps
(`GDEFCORE_Module_Step`, from N to N + 1) and read-time upcasters
(`GDEFCORE_Module_Upcaster`, the shape of N into that of N + 1), each at most
once per version below its own; there are no steps back. A step stages a
changeset on the migration's catalog and applies it with
`gdefcore_migration_apply`, in the step's write: what it writes is stamped
with the step's target. It reads its component's data in the shape it
starts from. A read of an entity whose module declares upcasters runs them
on each language's tree, from the version of the newest revision up to the
one read, or of the draft, up to where the tenant's current data stands. Core
writes every language in every save, so the shared values and each
translation are in that one version's shape.

**One migration path.** `gdefcore_schema_migrate` brings a tenant forward:
core first, then each module by name, every step in turn. It checks
everything first and writes nothing on a refusal, naming the component and
both versions: data at a version with no step from it (a gap), data newer
than the installed component, data of a module not installed. Each step
commits in a write of its own with its row in the migration table
(`core.migration`, keyed `<component>:<from>` in ten digits, text
`<from> <to>`) and the version it reaches, because the next step reads what
it wrote; a failed step leaves the tenant at the last version reached, under
maintenance. A live upgrade (a host with a module installed above the
tenant's version) and a restore of older data (subjects.md, "Backups") both
call it, so the same tenant brought forward either way is written alike.
`tools/check-migration.sh` plants a migration skipped at import, a revision
upcast as the wrong version, a step that rewrites the migration table's
history, a restore that dates its steps by its own clock, and a write that
records the installed version over data that is behind, each red by name.

## Hooks

A hook is an event, an alter, or a decision.

An event tells every subscriber and has no result. An alter hands every
subscriber one shared value, in order. A decision is allow, deny, or no
opinion: any deny wins, otherwise any allow wins, otherwise the fire is
deny. No subscribers on an event or an alter do nothing. No subscribers
on a decision deny.

Subscribers name `before` and `after` against module names. The host
sorts each hook for each tenant. A cycle names both modules and refuses
the changeset; other tenants stay ready. A larger weight runs later.
Equal weights run in ascending module-name order, compared as raw bytes.
Registration order does not decide. The chain is data, rebuilt when the
config epoch changes.

Apply fires `presave`, `validate`, then `save` or `delete`, then
`revision` for a save, inside the one port write. Any failure aborts that
write. `after-commit` runs only after the write has committed, and its
failure does not roll the write back.

No hook decides who may edit a template, and no decision hook can refuse what
a grant allows: a module that wants to widen who edits supplies a grant, and
one that wants to narrow it grants less (templates.md, "Who may edit a
template").

The kernel fires one alter hook of its own, `layout` (`GDEFCORE_HOOK_LAYOUT`),
when it has chosen the layout of a page (layouts.md): the shared value is the
layout's name, a subscriber may name another, and a subscriber can change
nothing else. It is a hook name like any other, with no registry: a module
subscribes to it by name, as an alter. A module that subscribes to it as an
event or a decision is not fired as an alter, and changes nothing.

On a read, a failing event or alter is skipped, counted, and named. A
failing decision fails the call. An access-relevant subscriber fails the
call when it fails. An access contribution from a subscriber that did not
declare it is refused.

## Loaders

The host looks up one symbol, `gdefcore_module_manifest`. Module code
does not search the process for symbols. A native library is opened only
when the caller passes the full-trust flag. A module built against
another core namespace token is refused, and the error names both tokens.

Before a native call the host records that the call has entered, and
clears the record when the call returns. At the next open, a record that
is still set means the module is quarantined: it is not called, and it
stays off until a human enables it again. The record is a stored flag.

A guest is the same entry, handed over as a function table, without the
full-trust flag. `lang-wasm` will fill that table later. This library
does not parse Wasm bytecode and does not depend on `lang-wasm`.

An optional capability is a named, versioned function table. Lookup
returns the table, or NULL when the module is not enabled or the version
does not match. The host does not search for the functions. A route
handler and a template variable's provider are such tables (see Declared
tables).
