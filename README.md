# Prototype 2 — End-to-End FHE SQL Query Execution

A terminal-driven SQL client/server system where database contents remain
encrypted at rest and during server-side query execution. The server never
holds the client's private key and never decrypts data.

## Quick Start

```bash
cd "Prototype 2"
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(nproc)

# Step 1: generate FHE keys and encrypt the database (client-side)
./bin/prototype2_client --setup

# Step 2: start the server (Terminal 1)
./bin/prototype2_server --port 7777

# Step 3: start the client (Terminal 2)
./bin/prototype2_client --port 7777
```

By default, persistent keys, encrypted tables, and catalog metadata are stored
under `./data/`:

```text
data/
├── keys/
│   ├── cryptocontext.bin
│   ├── key-public.bin
│   ├── key-eval-mult.bin
│   └── client/key-private.bin
└── database/
    ├── catalog.txt
    └── <encrypted table data>
```

The setup command reuses an existing complete keyset and does not re-encrypt
tables that are already present. If encrypted data exists but the keyset is
incomplete, setup stops instead of generating incompatible keys.

Then at the `SQL>` prompt:

```sql
SELECT id, salary FROM employees WHERE id = 10 AND age > 3;
SELECT * FROM employees WHERE age >= 5 ORDER BY salary DESC LIMIT 3;
SELECT id, age FROM employees WHERE id != 5 ORDER BY age ASC;
SELECT id, name FROM employees WHERE name = 'Alice';
SELECT e.id, e.name, d.department_name
FROM employees AS e
JOIN departments AS d ON e.department_id = d.id;
SELECT e.id, e.age, d.department_name
FROM employees e
JOIN departments d ON e.department_id = d.id
WHERE e.age > 5;
```

Expected output (first query):
```
id | salary
---+-------
10 | 14
(1 row)
```

## Run Tests

```bash
cd build && ctest --output-on-failure
# 69/69 tests pass
```

## Run Benchmark

```bash
./bin/prototype2_benchmark
```

## Supported SQL

### Data definition (DDL)

The first supported DML/DDL-style operation is table creation:

```sql
CREATE TABLE projects (
    id INT64,
    name STRING(32),
    budget INT64
);
```

`CREATE TABLE` supports `INT64` and fixed-width `STRING(n)` columns. The table
schema is sent to the server, persisted in `data/database/catalog.txt`, and
loaded again after server restarts. Creating an existing table returns an
error.

Example:

```sql
CREATE TABLE professor (
    id INT64,
    name STRING(16),
    department_id INT64,
    salary INT64
);
```

### Data insertion (DML)

```sql
INSERT INTO projects (id, name, budget)
VALUES (1, 'Alpha', 1000), (2, 'Beta', 2000);
```

The client validates each value against the local catalog, encodes fixed-width
strings into physical character columns, encrypts every value with the client
FHE context, and sends only serialized ciphertexts to the server. The server
assigns the next encrypted chunk and row offset, then stores the ciphertexts
using the same encrypted columnar filesystem storage used by the initial
datasets. The server never receives or decrypts inserted values.

The current implementation requires every table column to be listed and limits
one `INSERT` statement to one encrypted chunk (`slotCount` rows). `NULL`,
defaults, and partial-column inserts are not supported yet. Integer values are
restricted to `[0, 128]`, strings must be ASCII and fit their declared
`STRING(n)` width, and oversized integer literals are rejected before
encryption.

Example:

```sql
INSERT INTO professor (id, name, department_id, salary)
VALUES (1, 'DrSmith', 1, 95), (2, 'DrJones', 2, 110);
```

```sql
SELECT col1, col2, ...   -- or SELECT *
FROM table [AS alias]
[INNER] JOIN table [AS alias] ON qualified_column = qualified_column
[WHERE expr]
[ORDER BY column [ASC|DESC], column [ASC|DESC], ...]
[LIMIT n]

-- Expressions:
column = literal
column != literal
column > integer
column < integer
column >= integer
column <= integer
expr AND expr
expr OR expr
NOT expr
```

### Supported query examples

Single-table filtering:

```sql
SELECT id, salary
FROM employees
WHERE id = 10 AND age > 3;
```

String equality and inequality:

```sql
SELECT id, name
FROM employees
WHERE name = 'Alice';

SELECT id
FROM employees
WHERE name != 'Alice';
```

Inner equality JOIN:

```sql
SELECT e.id, e.name, d.department_name
FROM employees AS e
JOIN departments AS d
  ON e.department_id = d.id;
```

JOIN with a left-table WHERE predicate:

```sql
SELECT e.id, e.age, d.department_name
FROM employees e
JOIN departments d
  ON e.department_id = d.id
WHERE e.age > 5;
```

`WHERE` predicates and JOIN equality masks are evaluated over encrypted
ciphertexts on the server. `ORDER BY` and `LIMIT` are applied by the client
after result decryption.

## Supported Tables

```
employees: id INT64, age INT64, salary INT64, department_id INT64,
           name STRING(16)
departments: id INT64, department_name STRING(16)
```

Values must be in [0, 128] due to BFV plaintext modulus p=257.
String columns use fixed-width ASCII encoding. String predicates currently
support `=` and `!=`; the configured sample columns support up to 16 ASCII
characters. Unicode, `LIKE`, and string ordering are not supported.

Each networked `SELECT`, `CREATE TABLE`, and `INSERT` request also carries a
non-secret cryptographic bundle containing the fixed BFV context, public key,
evaluation key, and parameter metadata. The server compares this bundle with
its fixed database context before processing the request. The private key is
never included in the bundle or sent over the network.

## Unsupported (Future Work)

- LEFT/RIGHT/FULL OUTER JOIN, CROSS JOIN, multiple JOIN clauses
- Non-equality JOIN conditions
- GROUP BY, aggregates, HAVING
- NULL, BETWEEN, IN, LIKE
- String ordering comparisons and Unicode strings
- Transactions, MVCC, WAL
- Distributed sharding
- Encrypted indexes / ORAM
- Full query structure confidentiality

The current JOIN executor uses encrypted nested-loop evaluation and the setup
path ingests JOIN test data with one logical row per encrypted chunk. This is
correct but substantially slower than the single-table execution path for
larger datasets.

## Architecture

See [`docs/project-overview.md`](docs/project-overview.md) for the complete
Prototype 1 + Prototype 2 architecture and execution flow.

Focused references:

- [`docs/architecture.md`](docs/architecture.md)
- [`docs/query-lifecycle.md`](docs/query-lifecycle.md)
- [`docs/security-model.md`](docs/security-model.md)

## Security Notice

This prototype uses N=128 ring dimension for demonstration speed. This does NOT
provide cryptographic security. Production use requires N ≥ 4096 with
`HEStd_128_classic` or higher. See `docs/security-model.md`.
