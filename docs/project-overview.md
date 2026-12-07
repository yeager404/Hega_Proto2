# Encrypted SQL Database — Complete Project Overview

This document describes one integrated end-to-end encrypted SQL database
project. The project combines a SQL front end, an encrypted query protocol, an
OpenFHE BFV runtime, encrypted columnar storage, and a server-side encrypted
execution engine.

The `proto1` components provide the cryptographic, storage, ingestion, batch,
expression, and physical-operator foundation. The `proto2` components provide
the SQL language, catalog, planner, query package, transport, JOIN execution,
result decoding, and terminal workflow. These are connected implementation
layers of one system, not separate products or independent query engines.

```text
SQL interface and query compiler
    ↓
Encrypted query package and transport
    ↓
Encrypted execution and JOIN engine
    ↓
BFV cryptography, encrypted storage, and CSV ingestion
```

---

## 1. Goals and non-goals

### Goals

The project demonstrates:

- BFV encryption of database values before storage.
- Client-side encryption of query literals.
- Server-side homomorphic predicate evaluation.
- Encrypted Boolean masks for filtering and JOIN matching.
- Encrypted result transport from server to client.
- A clear client/server key boundary.
- A SQL-facing architecture that can be extended with more operators later.

### Non-goals

This is not a production encrypted database. In particular, the prototype does
not currently provide:

- Production-strength cryptographic parameters.
- Complete query-structure confidentiality.
- Oblivious RAM or hidden access patterns.
- Encrypted indexes.
- Malicious-server verifiability.
- General SQL compatibility.
- Scalable JOIN execution.
- Transaction processing, MVCC, or recovery logging.

---

## 2. Integrated source layout

The source tree contains the integrated implementation layers:

```text
OpenFHE/
├── Prototype 1/
│   ├── include/proto1/
│   └── src/
└── Prototype 2/
    ├── include/proto2/
    ├── parser/
    ├── semantic/
    ├── planner/
    ├── query/
    ├── execution/
    ├── result/
    ├── transport/
    ├── client/
    └── server/
```

The [CMakeLists.txt](../CMakeLists.txt) compiles the selected `proto1` source
files into a static library and links the `proto2` library against it. The
executables therefore use one linked runtime:

```text
prototype2_client
prototype2_server
prototype2_tests
        ↓
     proto2
        ↓
     proto1
        ↓
     OpenFHE
```

---

## 3. Integrated component architecture

The following components work together as one execution stack.

### Cryptography, storage, and encrypted execution components

The `proto1` implementation layer provides:

- OpenFHE BFV context creation and key management.
- Encrypted vector and ciphertext abstractions.
- Homomorphic arithmetic.
- CSV ingestion and encryption.
- Encrypted column-chunk storage.
- Encrypted batch structures.
- Low-level encrypted expressions.
- Encrypted predicate evaluation.
- Table scan, filter, and projection operators.
- Encrypted result streaming.

Important implementation files include:

| Component | File |
|---|---|
| FHE interfaces | `Prototype 1/include/proto1/fhe_runtime.h` |
| BFV/OpenFHE implementation | `Prototype 1/src/crypto/bfv_context.cpp` |
| Encrypted storage interface | `Prototype 1/include/proto1/storage.h` |
| Filesystem storage | `Prototype 1/src/storage/filesystem_storage.cpp` |
| Encrypted batches | `Prototype 1/include/proto1/encrypted_batch.h` |
| CSV ingestion API | `Prototype 1/include/proto1/ingestion.h` |
| CSV ingestion implementation | `Prototype 1/src/catalog/ingestion.cpp` |
| Encrypted expression tree | `Prototype 1/include/proto1/expression.h` |
| Expression evaluator | `Prototype 1/src/expression/expression_executor.cpp` |
| Physical operators | `Prototype 1/include/proto1/operators.h` |
| Operator implementation | `Prototype 1/src/execution/operators.cpp` |
| Result stream | `Prototype 1/include/proto1/result_stream.h` |

### SQL, protocol, and application components

The `proto2` implementation layer provides:

- SQL parsing.
- SQL ASTs.
- Table aliases and qualified columns.
- Semantic analysis.
- Logical and physical planning.
- Query literal encryption.
- Serializable query packages.
- Server-side query validation.
- TCP request/response transport.
- SQL-specific result decoding.
- Client-side ordering and limiting.
- Encrypted nested-loop INNER JOIN execution.
- Terminal client and server programs.
- Persistent `CREATE TABLE` catalog management.

Important implementation files include:

| Component | File |
|---|---|
| SQL AST | `include/proto2/ast.h` |
| Parser | `parser/parser.cpp` |
| Catalog | `catalog/catalog.cpp` |
| Semantic analysis | `semantic/semantic.cpp` |
| Planner | `planner/planner.cpp` |
| Client/server crypto wrappers | `include/proto2/crypto_context.h` |
| Query encryption | `query/query_encryptor.cpp` |
| Query package | `query/query_package.cpp` |
| Server validation | `query/query_validator.cpp` |
| Query execution | `execution/query_executor.cpp` |
| Result format | `result/result.cpp` |
| Result decoding | `result/result_decoder.cpp` |
| TCP transport | `transport/transport.cpp` |
| Terminal client | `client/client_main.cpp` |
| Server process | `server/server_main.cpp` |

---

## 4. End-to-end architecture

```text
                         TRUSTED CLIENT
┌─────────────────────────────────────────────────────────────┐
│ SQL terminal                                                │
│   ↓                                                         │
│ SQL parser → AST                                            │
│   ↓                                                         │
│ Semantic analyzer + catalog                                 │
│   ↓                                                         │
│ Logical planner → physical plan                             │
│   ↓                                                         │
│ Query encryptor                                             │
│   - encrypts literals                                       │
│   - creates predicate nodes                                 │
│   - creates JOIN metadata                                   │
│   ↓                                                         │
│ Query package serializer                                    │
│   ↓                                                         │
│ TCP client transport                                        │
│                                                             │
│ ClientCryptoContext                                         │
│   - private key                                             │
│   - encryption                                              │
│   - decryption                                              │
└───────────────────────────────┬─────────────────────────────┘
                                │ encrypted query package
                                ▼
                         UNTRUSTED SERVER
┌─────────────────────────────────────────────────────────────┐
│ TCP server transport                                        │
│   ↓                                                         │
│ Query validator                                             │
│   ↓                                                         │
│ Query executor                                              │
│   ├── encrypted JOIN path                                   │
│   └── encrypted scan/filter/project path                    │
│             ↓                                               │
│       EncryptedStorage                                      │
│             ↓                                               │
│       Encrypted column chunks                               │
│             ↓                                               │
│       ExpressionExecutor                                   │
│             ↓                                               │
│       BFV homomorphic operations                            │
│   ↓                                                         │
│ Encrypted result batches                                    │
│   ↓                                                         │
│ TCP server transport                                        │
│                                                             │
│ ServerCryptoContext                                         │
│   - public/evaluation keys                                  │
│   - no private key                                          │
│   - no decryption API                                       │
└───────────────────────────────┬─────────────────────────────┘
                                │ encrypted result batches
                                ▼
                         TRUSTED CLIENT
┌─────────────────────────────────────────────────────────────┐
│ ResultDecoder                                               │
│   - decrypts masks and columns                              │
│   - removes rows whose mask is zero                         │
│   - reconstructs strings                                    │
│   ↓                                                         │
│ Client-side ORDER BY and LIMIT                              │
│   ↓                                                         │
│ Terminal result printer                                     │
└─────────────────────────────────────────────────────────────┘
```

The server executes the query over ciphertexts. The client decrypts only after
receiving the encrypted result batches.

---

## 5. Cryptographic foundation

### 5.1 BFV context

The OpenFHE BFV context is implemented in
`Prototype 1/src/crypto/bfv_context.cpp` and selected by the application
during setup:

```cpp
proto1::FHEParameterSet params;
params.id                  = "bfv-257-depth12";
params.plaintextModulus    = 257;
params.multiplicativeDepth = 12;
params.ringDimension       = 128;
```

The context is created through:

```cpp
proto1::createBFVContext(params);
```

The underlying implementation:

1. Creates an OpenFHE BFV crypto context.
2. Enables public-key encryption.
3. Enables key switching.
4. Enables leveled homomorphic evaluation.
5. Generates a key pair.
6. Generates multiplication evaluation keys.
7. Exposes the context through project-specific interfaces.

The OpenFHE types remain hidden inside the cryptographic runtime. Higher layers work with
`proto1::EncryptedVector` and `proto1::FHEKeyContext`.

### 5.2 Client and server contexts

The application makes the trust boundary explicit:

```text
ClientCryptoContext
    wraps proto1::ClientKeyContext
    owns the private key
    can encrypt and decrypt

ServerCryptoContext
    wraps proto1::FHEKeyContext
    owns public/evaluation keys
    can evaluate ciphertexts
    cannot decrypt
```

The client saves:

```text
<keys-dir>/
├── server/
└── client/
    └── key-private.bin
```

The server is started with the same key directory but loads only the
server-side context. The private key is not sent over TCP.

### 5.3 Homomorphic operations

The FHE interface provides:

```cpp
encrypt()
decrypt()
evalAdd()
evalSub()
evalMult()
evalAddPlain()
evalMultPlain()
evalNegate()
deserialize()
deserializeWithSize()
```

These operations are used by the query executor and encrypted expression
evaluator.

---

## 6. Encrypted data representation

### 6.1 Columnar encrypted storage

Data is stored by table, column, partition, and chunk:

```text
<data-dir>/
└── <table>/
    └── <column>/
        └── p<partition>/
            ├── chunk_<id>.bin
            └── chunk_<id>.meta.json
```

For example:

```text
data/database/
├── employees/
│   ├── id/
│   ├── age/
│   ├── salary/
│   ├── department_id/
│   └── name#0 ... name#15/
└── departments/
    ├── id/
    └── department_name#0 ... department_name#15/
```

The filesystem implementation is provided by the encrypted storage layer.

### 6.2 Chunk metadata

Each encrypted column chunk contains:

```text
tableId
columnId
partitionId
chunkId
logicalRowStart
logicalRowCount
paramSetId
keyId
slotCount
ciphertextCount
```

The binary chunk stores serialized ciphertexts. The metadata is stored
separately as JSON.

Within an encrypted batch, corresponding slot positions represent corresponding
logical rows:

```text
slot 0 of id       = row 0 id
slot 0 of salary   = row 0 salary
slot 0 of age      = row 0 age
```

### 6.3 Packed ciphertexts

A chunk normally contains one packed ciphertext. Multiple logical rows occupy
different slots in that ciphertext. Padding slots are filled with zeroes and
are excluded using the logical row count and selection mask.

The current JOIN executor requires one logical row per chunk. This is a
correctness and implementation constraint of the current prototype, not a
general FHE requirement.

---

## 7. Data ingestion

The setup command in `client/client_main.cpp` performs ingestion for both
tables:

```text
data.csv          → employees
departments.csv   → departments
```

The ingestion pipeline is supplied by the encrypted data layer:

```text
CSV
  ↓
proto1::readCSV()
  ↓
PlaintextBatch
  ↓
proto1::encryptAndStore()
  ↓
FHEKeyContext::encrypt()
  ↓
EncryptedColumnChunk
  ↓
EncryptedStorage::putChunk()
```

The client performs this setup locally, so plaintext CSV values are present
only in the trusted setup process before encryption.

After changing either CSV file, rerun setup to regenerate the encrypted
storage:

```bash
./bin/prototype2_client --setup
```

The running server must then use the regenerated keys and data directory.

### 7.1 Integer columns

Integer fields are parsed and stored as encrypted integer values.

The current BFV comparison logic requires values in the positive half of the
plaintext field:

```text
0 through 128
```

This is required for the current greater-than and less-than interpretation.

### 7.2 String columns

Strings are represented as fixed-width ASCII character columns.

For a schema column:

```text
name STRING(16)
```

the physical encrypted columns are:

```text
name#0, name#1, ..., name#15
```

Each character is encoded as an integer ASCII value. Short strings are padded
with zeroes.

String equality compares every character position and combines the encrypted
character masks. String predicates currently support only:

```sql
name = 'Alice'
name != 'Alice'
```

Unicode, `LIKE`, and string ordering are not supported.

---

## 8. Catalog and schema layers

There are two related schema representations.

### Physical ingestion schema

The ingestion layer uses `proto1::TableSchema` and `proto1::ColumnSchema` for:

- CSV validation.
- Type conversion.
- String-width validation.
- Physical encrypted-column generation.

Its types include:

```text
INT32
INT64
BOOL
STRING
```

### SQL catalog

The SQL layer uses its catalog for:

- SQL table lookup.
- Column resolution.
- Alias resolution.
- Type checking.
- JOIN validation.
- Query planning.
- Query-package validation.

The default SQL catalog contains:

```text
employees
    id            INT64
    age           INT64
    salary        INT64
    department_id INT64
    name          STRING(16)

departments
    id              INT64
    department_name STRING(16)
```

The two schema representations describe the same physical datasets for
different connected stages: the physical schema controls CSV conversion and
encrypted columns, while the SQL catalog controls name resolution, type
checking, planning, and query validation.

---

## 9. SQL processing pipeline

### 9.1 Parsing

The SQL parser is a recursive-descent parser. It converts SQL into
`SelectStatement` and `ASTExpr` objects.

Supported syntax includes:

```sql
SELECT column1, column2
FROM table
WHERE expression
ORDER BY column ASC
LIMIT n;
```

The parser also understands:

- `CREATE TABLE` with `INT64` and `STRING(n)` columns
- `INSERT INTO ... VALUES` with encrypted integer and ASCII string values
- `SELECT *`
- Table aliases
- `AS`
- `INNER JOIN`
- `JOIN`
- Qualified references such as `e.id`
- Integer and string literals
- Parenthesized expressions
- `AND`, `OR`, and `NOT`
- A trailing semicolon

The interactive client buffers input lines and waits for a statement
terminator before executing the query. Newline formatting is for readability;
the newline itself is not a SQL execution boundary.

### 9.1.1 Supported query forms

#### Table creation

```sql
CREATE TABLE projects (
    id INT64,
    name STRING(32),
    budget INT64
);
```

Table creation is a metadata operation. The client sends the schema to the
server, the server checks for duplicate names, updates the persistent catalog,
and reports success or failure. The schema survives server restarts.

#### Row insertion

```sql
INSERT INTO projects (id, name, budget)
VALUES (1, 'Alpha', 1000);
```

The client converts each row into the same physical column chunks used by the
seed data, encrypts every value, and sends ciphertext bytes plus non-sensitive
storage metadata. The server validates the metadata and persists the chunks
without access to plaintext values. A statement currently contains at most one
ciphertext chunk and must specify every column.
Integer values are restricted to `[0, 128]` for the configured BFV comparison
scheme, strings must be 7-bit ASCII and fit their declared width, and integer
literal overflow is rejected before encryption.

Every networked request carries the fixed database crypto bundle: BFV context
bytes, public key, evaluation/relinearization key, and parameter metadata.
The server compares the received non-secret bundle with its fixed database
bundle before execution. The private key is client-only and is never serialized
or transmitted.

The current SQL surface is intentionally narrow but covers the following query
families.

#### Single-table projection

```sql
SELECT id, salary
FROM employees;

SELECT *
FROM employees;
```

`SELECT *` expands to the catalog columns. Internal columns needed for sorting
may also be fetched, but only the originally requested columns are displayed.

#### Integer filtering

```sql
SELECT id, salary
FROM employees
WHERE age = 5;

SELECT id
FROM employees
WHERE salary != 10;

SELECT id
FROM employees
WHERE age > 5;

SELECT id
FROM employees
WHERE age < 10;

SELECT id
FROM employees
WHERE age >= 5;

SELECT id
FROM employees
WHERE age <= 10;
```

Supported integer comparison operators are `=`, `!=`, `>`, `<`, `>=`, and
`<=`.

#### Boolean predicate combinations

```sql
SELECT id
FROM employees
WHERE age > 5 AND salary < 20;

SELECT id
FROM employees
WHERE age < 3 OR age > 18;

SELECT id
FROM employees
WHERE NOT (age = 5);

SELECT id
FROM employees
WHERE (age > 5 AND salary < 20) OR id = 1;
```

`AND`, `OR`, and `NOT` become encrypted arithmetic over 0/1 masks.

#### String equality and inequality

```sql
SELECT id, name
FROM employees
WHERE name = 'Alice';

SELECT id
FROM employees
WHERE name != 'Alice';
```

String values and string literal characters are represented as encrypted
fixed-width ASCII values. Only `=` and `!=` are supported for strings.

#### Ordering and limiting

```sql
SELECT id, salary
FROM employees
WHERE age >= 5
ORDER BY salary DESC
LIMIT 3;

SELECT id, age
FROM employees
ORDER BY age ASC;
```

`ORDER BY` supports one or more integer columns with `ASC` or `DESC`.
`LIMIT` accepts a non-negative integer. Both operations occur after
decryption on the trusted client.

#### Inner equality JOIN

```sql
SELECT e.id, e.name, d.department_name
FROM employees AS e
JOIN departments AS d
  ON e.department_id = d.id;
```

`INNER JOIN` may be written explicitly:

```sql
SELECT e.id, d.department_name
FROM employees AS e
INNER JOIN departments AS d
  ON e.department_id = d.id;
```

JOIN columns must be qualified by their aliases and the `ON` condition must be
an equality between columns.

#### JOIN with encrypted WHERE predicates

Predicates may refer to the left table:

```sql
SELECT e.id, e.age, d.department_name
FROM employees e
JOIN departments d
  ON e.department_id = d.id
WHERE e.age > 5;
```

They may also refer to the joined table:

```sql
SELECT e.id, d.department_name
FROM employees e
JOIN departments d
  ON e.department_id = d.id
WHERE e.age >= 4 AND d.id >= 4;
```

Both the JOIN mask and the WHERE mask remain encrypted until result decoding
on the client.

#### Combined query forms

Projection, string/integer predicates, Boolean expressions, JOINs, ordering,
and limits can be combined where the current semantic restrictions allow them:

```sql
SELECT e.id, e.name, d.department_name
FROM employees e
JOIN departments d
  ON e.department_id = d.id
WHERE e.age >= 5 AND d.id != 2
ORDER BY e.age DESC
LIMIT 3;
```

The current JOIN executor is optimized only for the supported narrow path and
requires setup data with one logical row per encrypted chunk.

### 9.1.2 Unsupported query forms

The following are not currently supported:

- `LEFT JOIN`, `RIGHT JOIN`, `FULL OUTER JOIN`, and `CROSS JOIN`.
- More than one JOIN clause.
- Non-equality JOIN conditions.
- `GROUP BY`, aggregate functions, and `HAVING`.
- `NULL`, `IS NULL`, and `IS NOT NULL`.
- `BETWEEN` and `IN`.
- `LIKE`.
- String ordering comparisons.
- Unicode string values.
- General subqueries, aliases for expressions, and transactions.

These limitations are enforced or surfaced during parsing, semantic analysis,
validation, or execution depending on the feature.

### 9.2 Semantic analysis

The semantic analyzer checks the parsed statement before encryption:

- Tables exist.
- Aliases are valid.
- Qualified columns refer to the correct table.
- Unqualified columns are not ambiguous.
- Operators are compatible with column types.
- JOIN conditions use qualified columns.
- JOIN columns have compatible types.
- String predicates use supported operators.
- `ORDER BY` columns exist.
- `LIMIT` is non-negative.

Errors at this stage are client-side validation errors. No query package is
sent to the server.

### 9.3 Planning

The planner creates:

```text
Logical plan
    Project
      Filter
        Scan
```

For a query such as:

```sql
SELECT id, salary
FROM employees
WHERE age >= 5
ORDER BY salary DESC
LIMIT 3;
```

the logical plan includes `salary` in the internal projection even if it is
already selected, because the client needs it to sort the decrypted rows.

The physical plan contains:

```text
tableName
tableAlias
scanColumns
projectColumns
hasFilter
JOIN metadata
```

Predicate and projection columns are converted into the physical columns
needed by the encrypted scan. String logical columns expand into their
character-position columns.

### 9.4 Query encryption

The query encryptor transforms plaintext literals into ciphertexts:

```sql
WHERE age >= 5
```

becomes conceptually:

```text
ColumnRef(age)
LiteralRef(Enc(5))
GreaterEqual
```

The server receives the encrypted literal, not the plaintext value `5`.

The query package contains visible metadata such as:

```text
table name
column names
operators
projection list
JOIN structure
FHE parameter identifier
```

It contains encrypted data for:

```text
integer literals
string literal characters
```

---

## 10. Query package and transport

The client serializes the query into a `QueryPackage`.

The package includes:

```text
protocol version
query identifier
table and alias metadata
scan columns
project columns
predicate node array
encrypted literals
FHE parameter metadata
JOIN metadata
```

Predicate trees are represented as a flat array of nodes. Nodes refer to other
nodes by index. Literal nodes refer to entries in the encrypted-literal list.

The transport uses TCP with length-prefixed binary frames:

```text
message type
payload length
serialized payload
```

The transport provides framing and serialization. It is not a replacement for
TLS and does not hide metadata from a network observer.

---

## 11. Server validation

When the server receives a query package, `QueryValidator` checks:

- Protocol version.
- Referenced table names.
- Scan columns.
- Projection columns.
- Joined table and joined columns.
- FHE parameter set identifier.
- Presence of encrypted literals.
- Predicate node indexes.
- Predicate literal references.
- String predicate metadata.

The server validates the package before it accesses table data.

Validation does not decrypt literals. It checks their metadata and ciphertext
presence.

---

## 12. Encrypted predicate evaluation

The query compiler converts predicate nodes to `proto1::Expression` objects.
The encrypted expression evaluator then evaluates the expression over an
`EncryptedBatch`.

### 12.1 Equality

For plaintext modulus `p`, equality uses:

```text
EQ(a, b) = 1 - (a - b)^(p - 1)
```

By Fermat's little theorem:

```text
(a - b)^(p - 1) = 0 when a = b
(a - b)^(p - 1) = 1 when a != b
```

Therefore the result is a 0/1 encrypted mask.

### 12.2 Greater-than and less-than

The current evaluator determines the sign of a modular difference over the
supported positive range. Greater-than is constructed from equality tests over
the positive half of the modulus, and less-than is implemented by reversing
the operands:

```text
LT(a, b) = GT(b, a)
```

This is computationally expensive, especially for `p = 257`, because the
current direct construction evaluates many equality terms.

### 12.3 Boolean composition

For encrypted masks `M1` and `M2`:

```text
AND(M1, M2) = M1 * M2
OR(M1, M2)  = M1 + M2 - M1*M2
NOT(M)      = 1 - M
```

The query executor composes higher-level comparison forms from these
operations:

```text
a != b  = NOT(a = b)
a >= b  = GT(a, b) OR EQ(a, b)
a <= b  = LT(a, b) OR EQ(a, b)
```

The server never converts these masks to plaintext.

---

## 13. Single-table execution

For a single-table query, the query executor constructs the encrypted
pipeline:

```text
TableScanExec
    ↓
FilterExec
    ↓
ProjectExec
    ↓
EncryptedResultStream
```

### `TableScanExec`

The table scan:

1. Lists available chunks using `EncryptedStorage::listChunks()`.
2. Loads required columns with `getChunk()`.
3. Builds an encrypted batch.
4. Returns one batch at a time.

### `FilterExec`

The filter:

1. Receives an encrypted batch.
2. Evaluates the encrypted expression tree.
3. Attaches an encrypted selection mask.
4. Returns the batch without decrypting it.

### `ProjectExec`

The projection stage retains only the physical encrypted columns requested by
the physical plan.

### Result conversion

The query executor converts each encrypted batch to an
`EncryptedResultBatch` containing:

```text
encrypted projected columns
encrypted selection mask
logical row count
batch identifier
```

The batch is serialized and sent to the client.

---

## 14. JOIN execution

JOIN support is implemented in the query executor as a specialized encrypted
path rather than as a general-purpose physical operator.

Supported form:

```sql
SELECT e.id, e.name, d.department_name
FROM employees AS e
JOIN departments AS d
  ON e.department_id = d.id
WHERE e.age > 5;
```

### 14.1 Current algorithm

The executor performs an encrypted nested-loop JOIN:

```text
for every encrypted employee row i:
    for every encrypted department row j:
        load encrypted employee and department columns
        joinMask(i,j) = EQ(e.department_id, d.id)
        whereMask(i,j) = encrypted WHERE evaluation
        finalMask(i,j) = joinMask(i,j) * whereMask(i,j)
        emit encrypted result pair
```

The JOIN equality is evaluated using the same encrypted expression machinery
as ordinary equality predicates.

### 14.2 WHERE predicates in JOINs

If the `WHERE` clause references only the left table, such as:

```sql
WHERE e.age > 5
```

the current executor can compute the WHERE mask once per employee row and
reuse it for department candidates.

If the `WHERE` clause references the joined table, such as:

```sql
WHERE e.age >= 4 AND d.id >= 4
```

the executor builds a full encrypted pair containing both aliases and
evaluates the predicate against that pair.

The final mask is still computed homomorphically:

```text
finalMask = joinMask * whereMask
```

### 14.3 JOIN restrictions

The current implementation supports:

- One JOIN clause.
- INNER JOIN semantics.
- Equality in the `ON` condition.
- Qualified JOIN columns.
- The configured `employees` and `departments` tables.
- One logical row per encrypted chunk.

It does not yet support:

- Multiple JOINs.
- LEFT, RIGHT, or FULL OUTER JOIN.
- CROSS JOIN.
- Non-equality JOIN conditions.
- General optimized multi-table planning.
- Chunked multi-row JOIN execution.
- Encrypted indexes or hash joins.

The row-at-a-time implementation is suitable for demonstration data but is
not scalable.

---

## 15. Result decryption and reconstruction

The server returns ciphertexts. The server does not know which rows matched.

The client-side `ResultDecoder`:

1. Deserializes result ciphertexts.
2. Decrypts the selection mask.
3. Discards rows whose mask is zero.
4. Decrypts selected column values.
5. Reconstructs fixed-width strings from character columns.
6. Produces client-side result rows.

For a string column such as `name`, the decoder combines:

```text
name#0, name#1, ..., name#15
```

into a normal displayed string, stopping at zero padding.

Plaintext verification is currently disabled in the client. The displayed
rows come from the encrypted result batches returned by the server and then
decrypted by the client.

---

## 16. ORDER BY and LIMIT

`ORDER BY` and `LIMIT` are currently client-side operations.

The server does not perform encrypted sorting or encrypted truncation.

The client:

1. Requests any ORDER BY columns needed for sorting.
2. Decrypts the returned rows.
3. Sorts the rows locally.
4. Applies the LIMIT.
5. Displays only the columns originally requested by the user.

This design avoids expensive homomorphic sorting circuits. It does reveal
result-batch and access metadata to the server, but it keeps the implementation
practical for the current prototype.

---

## 17. Complete lifecycle example

For:

```sql
SELECT e.id, e.name, d.department_name
FROM employees e
JOIN departments d
  ON e.department_id = d.id
WHERE e.age > 5;
```

the combined system behaves as follows.

### Client

1. The terminal buffers input until `;`.
2. The parser creates a `SelectStatement`.
3. Semantic analysis validates both tables, aliases, columns, and operators.
4. The planner records:
   - employee table and alias `e`
   - department table and alias `d`
   - join columns `e.department_id` and `d.id`
   - projected columns
   - predicate columns
5. The query encryptor encrypts literal `5`.
6. The query package stores the predicate structure and encrypted literal.
7. The package is serialized and sent over TCP.

### Server

8. The server validates the package.
9. The executor lists encrypted employee and department chunks.
10. For each row pair, it loads ciphertexts from encrypted storage.
11. It computes:

```text
joinMask = EQ(e.department_id, d.id)
whereMask = GT(e.age, Enc(5))
finalMask = joinMask * whereMask
```

12. It serializes projected encrypted columns and `finalMask`.
13. It returns encrypted result batches.

### Client

14. The client deserializes the result batches.
15. The client decrypts the masks and projected values.
16. It keeps rows with mask `1`.
17. It reconstructs `name`.
18. It prints the result.

At no point does the server decrypt an employee value, department value,
literal, JOIN key, predicate mask, or final result.

---

## 18. Security and information visibility

### Protected from the server

The server does not receive:

- The private key.
- Plaintext table values.
- Plaintext query literals.
- Plaintext intermediate masks.
- Plaintext final results.

### Visible to the server

The server can observe:

- Table names.
- Alias names.
- Column names.
- Projection shape.
- Predicate operators.
- JOIN structure.
- Ciphertext sizes.
- Number of chunks.
- Storage access patterns.
- Timing and resource usage.
- Number and shape of result batches.

The current TCP framing is not TLS. A deployment requiring network
confidentiality or authentication needs an additional secure transport layer.

### Cryptographic warning

The configured ring dimension is `N = 128`, and security enforcement is
disabled for demonstration speed. These settings are not production secure.
A production design would require carefully selected OpenFHE parameters and
security validation, such as an appropriate ring dimension and security level.

---

## 19. Build and run

From the application directory:

```bash
mkdir build
cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(nproc)
```

Generate keys and encrypted storage:

```bash
./bin/prototype2_client --setup
```

Start the server:

```bash
./bin/prototype2_server --port 7777
```

Start the client:

```bash
./bin/prototype2_client --port 7777
```

Run tests:

```bash
ctest --output-on-failure
```

The test suite covers parsing, semantic analysis, planning, serialization,
encrypted execution, string predicates, and JOIN behavior.

---

## 20. Extension points

The architecture leaves several clear extension points.

### Better JOIN execution

Move JOIN execution toward a reusable physical operator and support:

- Multi-row chunks.
- Reused loaded ciphertexts.
- Chunk-level candidate evaluation.
- Better predicate pushdown.
- Encrypted indexes or oblivious lookup.

### Additional SQL operators

Add support for:

- More data types.
- `BETWEEN`.
- `IN`.
- `LIKE`.
- Aggregates.
- `GROUP BY`.
- Multiple JOINs.

Each operator needs coordinated changes to:

```text
AST
parser
semantic analyzer
planner
query encryptor
query validator
query executor
result decoder
tests
```

### Stronger privacy

Future security work could add:

- TLS or authenticated transport.
- ORAM-backed storage.
- Encrypted table and column identifiers.
- Query-oblivious planning.
- Verifiable computation.
- Result privacy controls.

### Unified schema model

The current system has separate `proto1` and `proto2` schema types. A future
refactor could define a shared schema contract while preserving physical
string-column expansion and SQL metadata.

---

## 21. Final conceptual model

The complete project can be understood as five connected layers:

```text
Layer 1 — SQL interface
    parser, AST, semantic analysis

Layer 2 — Query compiler
    logical/physical planner and query encryptor

Layer 3 — Encrypted query protocol
    QueryPackage, validator, TCP transport

Layer 4 — Encrypted execution engine
    JOIN executor
    scans, filters, projections, expressions, result streams

Layer 5 — Cryptographic data foundation
    OpenFHE BFV runtime, encrypted storage, ingestion,
    ciphertext serialization, and key contexts
```

The SQL and protocol components make the encrypted engine usable through SQL.
The cryptographic, storage, and execution components make every database
operation genuinely operate on encrypted data. Together these layers form one
end-to-end encrypted SQL query execution project.
