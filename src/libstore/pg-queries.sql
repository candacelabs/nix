-- name: Begin :exec
BEGIN ISOLATION LEVEL READ COMMITTED;

-- name: Commit :exec
COMMIT;

-- name: Rollback :exec
ROLLBACK;

-- name: ReadOnly :exec
SET default_transaction_read_only = on;

-- name: LockStore :one
SELECT store_id FROM nix_store.identity WHERE singleton FOR UPDATE;

-- name: ClaimStore :one
UPDATE nix_store.identity
SET store_id = $1
WHERE singleton AND (
    store_id = $1 OR (
        store_id IS NULL
        AND NOT EXISTS (SELECT 1 FROM nix_store.valid_paths)
        AND NOT EXISTS (SELECT 1 FROM nix_store.build_trace_v3)
    )
)
RETURNING store_id;

-- name: VerifyStore :one
SELECT store_id FROM nix_store.identity WHERE singleton AND store_id = $1;

-- name: RegisterValidPath :one
INSERT INTO nix_store.valid_paths (path, hash, registration_time, deriver, nar_size, ultimate, sigs, ca)
VALUES ($1, $2, $3, $4, $5, $6, $7, $8)
RETURNING id;

-- name: UpdatePathInfo :exec
UPDATE nix_store.valid_paths
SET nar_size = $1, hash = $2, ultimate = $3, sigs = $4, ca = $5
WHERE path = $6;

-- name: AddReference :exec
INSERT INTO nix_store.refs (referrer, reference) VALUES ($1, $2)
ON CONFLICT DO NOTHING;

-- name: QueryPathInfo :one
SELECT id, hash, registration_time, deriver, nar_size, ultimate, sigs, ca
FROM nix_store.valid_paths WHERE path = $1;

-- name: QueryReferences :many
SELECT path FROM nix_store.refs JOIN nix_store.valid_paths ON reference = id
WHERE referrer = $1;

-- name: QueryReferrers :many
SELECT path FROM nix_store.refs JOIN nix_store.valid_paths ON referrer = id
WHERE reference = (SELECT id FROM nix_store.valid_paths p WHERE p.path = $1);

-- name: InvalidatePath :exec
DELETE FROM nix_store.valid_paths WHERE path = $1;

-- name: AddDerivationOutput :exec
INSERT INTO nix_store.derivation_outputs (drv, id, path) VALUES ($1, $2, $3)
ON CONFLICT (drv, id) DO UPDATE SET path = EXCLUDED.path;

-- name: QueryValidDerivers :many
SELECT v.id, v.path FROM nix_store.derivation_outputs d
JOIN nix_store.valid_paths v ON d.drv = v.id WHERE d.path = $1;

-- name: QueryDerivationOutputs :many
SELECT id, path FROM nix_store.derivation_outputs WHERE drv = $1;

-- name: QueryPathFromHashPart :one
SELECT path FROM nix_store.valid_paths WHERE path >= $1 ORDER BY path LIMIT 1;

-- name: QueryValidPaths :many
SELECT path FROM nix_store.valid_paths;

-- name: RegisterRealisedOutput :exec
INSERT INTO nix_store.build_trace_v3 (drv_path, output_name, output_path, signatures)
VALUES ($1, $2, $3, $4);

-- name: UpdateRealisedOutput :exec
UPDATE nix_store.build_trace_v3 SET signatures = $1 WHERE drv_path = $2 AND output_name = $3;

-- name: DeleteRealisedOutputByName :exec
DELETE FROM nix_store.build_trace_v3 WHERE drv_path = $1 AND output_name = $2;

-- name: QueryRealisedOutput :one
SELECT id, output_path, signatures FROM nix_store.build_trace_v3
WHERE drv_path = $1 AND output_name = $2;

-- name: Vacuum :exec
VACUUM nix_store.valid_paths, nix_store.refs, nix_store.derivation_outputs, nix_store.build_trace_v3;
