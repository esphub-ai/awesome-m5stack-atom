// Plan which M5Stack Atom series projects and board targets to build, shard, and publish in GitHub Actions.
import { execFileSync } from "node:child_process";
import { appendFileSync } from "node:fs";
import { resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { repoRoot, supportedBoards, validateRepo } from "./validate.mjs";

export const versionPattern =
  /^([0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?|[0-9a-f]{7,40})$/;

const sharedBuildFiles = new Set(["sdk.version", "scripts/build.py", ".github/workflows/projects.yml"]);
const sharedBuildPrefixes = ["common/", "projects/common/"];
const metadataFilePattern = /^(?:project\.json|.*\.(?:webp|png|jpe?g))$/i;

// Factory firmware builds large upstream trees; give each target its own shard.
export const heavyProjectPattern = /(^|-)factory-demo(-|$)/;

function isSharedBuildInput(file) {
  return sharedBuildFiles.has(file) || sharedBuildPrefixes.some((prefix) => file.startsWith(prefix));
}

function splitTarget(target) {
  const idx = target.indexOf(":");
  if (idx === -1) return { slug: target, board: "" };
  return { slug: target.slice(0, idx), board: target.slice(idx + 1) };
}

export function shardTargets(targets) {
  if (!targets.length) return [];
  // Sort by (board, slug) for sccache locality across builds sharing an SoC/config.
  const sorted = [...targets].sort((a, b) => {
    const pa = splitTarget(a);
    const pb = splitTarget(b);
    return pa.board.localeCompare(pb.board) || pa.slug.localeCompare(pb.slug);
  });
  const shards = [];
  const remaining = [];
  for (const target of sorted) {
    if (heavyProjectPattern.test(splitTarget(target).slug)) {
      shards.push({ shard: shards.length + 1, targets: [target] });
    } else {
      remaining.push(target);
    }
  }
  if (remaining.length > 0) {
    const maxPerShard = remaining.length > 35 ? 8 : 5;
    const shardCount = Math.ceil(remaining.length / maxPerShard);
    const baseSize = Math.floor(remaining.length / shardCount);
    const extra = remaining.length % shardCount;
    let offset = 0;
    for (let i = 0; i < shardCount; i++) {
      const size = baseSize + (i < extra ? 1 : 0);
      shards.push({
        shard: shards.length + 1,
        targets: remaining.slice(offset, offset + size),
      });
      offset += size;
    }
  }
  return shards;
}

export function resolveVersion({ refType, refName, sha, manualVersion }) {
  if (manualVersion) {
    const trimmed = manualVersion.trim();
    if (!versionPattern.test(trimmed)) {
      throw Error(`Invalid version override: ${JSON.stringify(trimmed)}`);
    }
    return trimmed;
  }
  if (refType === "tag" && typeof refName === "string" && refName.startsWith("v")) {
    const candidate = refName.slice(1);
    if (!versionPattern.test(candidate)) {
      throw Error(`Invalid release tag version: ${JSON.stringify(refName)}`);
    }
    return candidate;
  }
  const normalizedSha = (sha || "").trim().toLowerCase();
  if (!/^[0-9a-f]{7,40}$/.test(normalizedSha)) {
    throw Error(`Invalid commit SHA: ${JSON.stringify(sha)}`);
  }
  return normalizedSha.slice(0, 12);
}

export function planBuilds({
  allProjects,
  changedFiles = null,
  eventName = "push",
  refType = "branch",
  refName = "main",
  sha = "",
  manualProject = "",
  manualBoard = "",
  manualVersion = "",
  manualPublish = true,
  manualPromote = true,
}) {
  const bySlug = new Map(allProjects.map((p) => [p.slug, p]));
  const version = resolveVersion({ refType, refName, sha, manualVersion });
  const isTag = refType === "tag" && typeof refName === "string" && refName.startsWith("v");
  const boardFilter = manualBoard ? manualBoard.trim() : "";
  if (boardFilter && !supportedBoards.has(boardFilter)) {
    throw Error(`Unknown board ID: ${boardFilter}`);
  }

  let buildSet;
  let metadataSet;

  if (manualProject) {
    const slug = manualProject.trim();
    if (!bySlug.has(slug)) throw Error(`Unknown project slug: ${slug}`);
    buildSet = new Set([slug]);
    metadataSet = new Set([slug]);
  } else if (
    eventName === "workflow_dispatch" ||
    isTag ||
    changedFiles === null ||
    changedFiles.some(isSharedBuildInput)
  ) {
    buildSet = new Set(bySlug.keys());
    metadataSet = new Set(bySlug.keys());
  } else {
    buildSet = new Set();
    metadataSet = new Set();
    for (const file of changedFiles) {
      if (!file.startsWith("projects/")) continue;
      const parts = file.split("/");
      const slug = parts[1];
      if (!bySlug.has(slug)) continue;
      const rest = parts.slice(2).join("/");
      metadataSet.add(slug);
      if (!metadataFilePattern.test(rest)) {
        buildSet.add(slug);
      }
    }
  }

  const buildTargets = [];
  const activeBuildSlugs = new Set();
  for (const slug of [...buildSet].sort()) {
    const project = bySlug.get(slug);
    const boards = boardFilter
      ? project.boards.filter((b) => b === boardFilter)
      : [...project.boards].sort();
    for (const board of boards) {
      buildTargets.push(`${slug}:${board}`);
      activeBuildSlugs.add(slug);
    }
  }
  if (manualProject && boardFilter && buildTargets.length === 0) {
    throw Error(`Project ${manualProject.trim()} does not declare support for board ${boardFilter}`);
  }

  const buildProjects = [...activeBuildSlugs].sort();
  const metadataProjects = [...metadataSet]
    .filter((slug) => bySlug.get(slug).sync_metadata !== false)
    .filter((slug) => !boardFilter || bySlug.get(slug).boards.includes(boardFilter))
    .sort();
  const publish =
    eventName === "workflow_dispatch"
      ? Boolean(manualPublish)
      : eventName === "push" && (refName === "main" || isTag);
  const promote =
    eventName === "workflow_dispatch" ? Boolean(manualPromote) : publish;

  return {
    version,
    buildProjects,
    buildTargets,
    metadataProjects,
    shards: shardTargets(buildTargets),
    publish,
    promote,
  };
}

function detectChangedFiles(eventName, baseSha, headSha) {
  if (eventName === "workflow_dispatch") return null;
  if (!baseSha || /^0+$/.test(baseSha)) return null;
  try {
    const output = execFileSync(
      "git",
      ["-C", repoRoot, "diff", "--name-only", baseSha, headSha || "HEAD"],
      { encoding: "utf8" },
    );
    return output
      .split(/\r?\n/)
      .map((line) => line.trim())
      .filter(Boolean);
  } catch {
    return null;
  }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const { sdk, projects } = await validateRepo();
  const eventName = process.env.GITHUB_EVENT_NAME || "push";
  const refType = process.env.GITHUB_REF_TYPE || "branch";
  const refName = process.env.GITHUB_REF_NAME || "main";
  const sha = process.env.GITHUB_SHA || "";
  const baseSha = process.env.BASE_SHA || "";
  const manualProject = process.env.INPUT_PROJECT || "";
  const manualBoard = process.env.INPUT_BOARD || "";
  const manualVersion = process.env.INPUT_VERSION || "";
  const manualPublish = process.env.INPUT_PUBLISH !== "false";
  const manualPromote = process.env.INPUT_PROMOTE !== "false";

  const changedFiles = detectChangedFiles(eventName, baseSha, sha);
  const plan = planBuilds({
    allProjects: projects.map((p) => ({ slug: p.slug, boards: p.boards, sync_metadata: p.sync_metadata })),
    changedFiles,
    eventName,
    refType,
    refName,
    sha,
    manualProject,
    manualBoard,
    manualVersion,
    manualPublish,
    manualPromote,
  });

  const outputs = {
    sdk_tag: sdk.tag,
    version: plan.version,
    projects: JSON.stringify(plan.buildProjects),
    targets: JSON.stringify(plan.buildTargets),
    metadata_projects: JSON.stringify(plan.metadataProjects),
    shards: JSON.stringify(plan.shards),
    publish: String(plan.publish),
    promote: String(plan.promote),
  };

  if (process.env.GITHUB_OUTPUT) {
    const lines = Object.entries(outputs).map(([k, v]) => `${k}=${v}\n`).join("");
    appendFileSync(process.env.GITHUB_OUTPUT, lines);
  }
  console.log(JSON.stringify(plan, null, 2));
}
