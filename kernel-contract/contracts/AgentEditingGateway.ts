// ARCH-EDIT-001 v1.0 DESIGN CONTRACT (not a Dopame built-in API).
export type DocumentId = string;
export type ObjectId = string;
export type Revision = number;
export type TxId = string;
export type JobId = string;
export type Scope = 'document:read' | 'document:preview' | 'document:write' | 'assets:import' | 'models:invoke';

export interface Principal {
  id: string;
  origin: 'human' | 'agent' | 'automation' | 'plugin';
  grantedScopes: Scope[];
  approvalToken?: string; // issued by host/app policy; never invented by an LLM
}
export interface ObjectRef { documentId: DocumentId; objectId: ObjectId; revision: Revision; }
export interface DocumentSnapshot {
  documentId: DocumentId;
  revision: Revision;
  width: number;
  height: number;
  nodes: Array<{ id: ObjectId; kind: string; parentId: ObjectId | null; name?: string }>;
}
export type EditOperation =
  | { op: 'layer.create'; targetId: ObjectId; args: { name: string; parentId: ObjectId | null } }
  | { op: 'layer.opacity.set'; targetId: ObjectId; args: { opacity: number } }
  | { op: 'layer.visibility.set'; targetId: ObjectId; args: { visible: boolean } }
  | { op: 'mask.stroke.apply'; targetId: ObjectId; args: { strokeAssetId: ObjectId } }
  | { op: 'effect.add'; targetId: ObjectId; args: { effectKind: string; params: Record<string, unknown> } }
  | { op: 'generated.attach'; targetId: ObjectId; args: { assetId: ObjectId; maskId: ObjectId } };
export interface EditTransaction {
  protocolVersion: '1.0';
  transactionId: TxId;
  documentId: DocumentId;
  expectedRevision: Revision;
  principal: Principal;
  operations: EditOperation[];
}
export type ErrorCode = 'INVALID_ARGUMENT' | 'REVISION_CONFLICT' | 'PERMISSION_DENIED' |
  'OUT_OF_BUDGET' | 'UNSUPPORTED' | 'INTERRUPTED' | 'INTERNAL_ERROR';
export type Result<T> = { ok: true; value: T } | { ok: false; code: ErrorCode; message: string };
export interface PreviewTicket { jobId: JobId; baseRevision: Revision; tileTicketIds: string[]; }
export interface CommitReceipt { transactionId: TxId; revision: Revision; committedAt: string; }
export interface EditEvent { documentId: DocumentId; revision: Revision; type: string; objectIds: ObjectId[]; }

/** Product-owned application layer, NOT the built-in acde:inspect interface. */
export interface AgentEditingGateway {
  snapshot(documentId: DocumentId, principal: Principal): Promise<Result<DocumentSnapshot>>;
  query(documentId: DocumentId, selector: string, principal: Principal): Promise<Result<ObjectRef[]>>;
  resolve(documentId: DocumentId, description: string, principal: Principal): Promise<Result<ObjectRef[]>>;
  validate(tx: EditTransaction): Promise<Result<{ warnings: string[] }>>;
  preview(tx: EditTransaction): Promise<Result<PreviewTicket>>;
  commit(tx: EditTransaction): Promise<Result<CommitReceipt>>;
  undo(documentId: DocumentId, revision: Revision, principal: Principal): Promise<Result<CommitReceipt>>;
  cancel(jobId: JobId, principal: Principal): Promise<Result<boolean>>;
  subscribe(documentId: DocumentId, principal: Principal): AsyncIterable<EditEvent>;
  listCapabilities(principal: Principal): Promise<Result<string[]>>;
}
