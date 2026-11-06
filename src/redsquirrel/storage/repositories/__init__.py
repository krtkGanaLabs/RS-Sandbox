"""Data access objects. Plain SQL, one module per aggregate.

Each DAO takes a ``Database`` and returns domain dataclasses, never sqlite3.Row.
Services depend on DAOs; DAOs depend on nothing above ``redsquirrel.domain``.
"""
