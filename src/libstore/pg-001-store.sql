-- Apply once, as the schema owner, before opening the store.
CREATE SCHEMA nix_store;

CREATE TABLE nix_store.identity (
    singleton boolean PRIMARY KEY DEFAULT true CHECK (singleton),
    store_id uuid
);
INSERT INTO nix_store.identity DEFAULT VALUES;

CREATE TABLE nix_store.valid_paths (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    path text COLLATE "C" UNIQUE NOT NULL,
    hash text NOT NULL,
    registration_time bigint NOT NULL,
    deriver text,
    nar_size bigint,
    ultimate integer CHECK (ultimate IN (0, 1)),
    sigs text,
    ca text
);

CREATE TABLE nix_store.refs (
    referrer bigint NOT NULL REFERENCES nix_store.valid_paths(id) ON DELETE CASCADE,
    reference bigint NOT NULL REFERENCES nix_store.valid_paths(id) ON DELETE RESTRICT,
    PRIMARY KEY (referrer, reference)
);
CREATE INDEX ON nix_store.refs (reference);

-- A path may reference itself. Remove that edge before enforcing RESTRICT.
CREATE FUNCTION nix_store.delete_self_refs() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    DELETE FROM nix_store.refs WHERE referrer = OLD.id AND reference = OLD.id;
    RETURN OLD;
END;
$$;
CREATE TRIGGER delete_self_refs BEFORE DELETE ON nix_store.valid_paths
    FOR EACH ROW EXECUTE FUNCTION nix_store.delete_self_refs();

CREATE TABLE nix_store.derivation_outputs (
    drv bigint NOT NULL REFERENCES nix_store.valid_paths(id) ON DELETE CASCADE,
    id text NOT NULL,
    path text NOT NULL,
    PRIMARY KEY (drv, id)
);
CREATE INDEX ON nix_store.derivation_outputs (path);

CREATE TABLE nix_store.build_trace_v3 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    drv_path text NOT NULL,
    output_name text NOT NULL,
    output_path text NOT NULL,
    signatures text,
    UNIQUE (drv_path, output_name)
);
