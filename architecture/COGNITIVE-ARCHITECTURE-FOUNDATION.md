# Sovereign Cognitive Architecture Foundation

- Status: FOUNDATIONAL DESIGN
- Scope: platform-independent cognitive architecture and its governing boundaries.
- Implementation status: partially implemented; G3 persistence provides persistent system identity, versioned state, provenance-bearing event history, and integrity checks. LEAP-002 adds a logical in-process default-deny governance core with typed sessions, consent, owner approval, scoped logical receipts, revocation, and concurrency tests. Production identity/cryptographic trust, durable audit/revocation, persistent semantic memory, retrieval, production source validation, calibrated confidence pipeline, physical erasure, reasoning, and remaining acceptance criteria are not yet implemented or verified. The typed in-memory memory/epistemic domain slice is implemented under LEAP-003.
- Resource posture: CPU-first, bounded, model-independent; GPU acceleration is optional.

## 1. Purpose

Sovereign is an independently developed cognitive system, not a wrapper whose identity or continuity belongs to an external model. Its cognitive architecture, identity, governance, memory, knowledge, and developmental history are Sovereign-controlled. Neural models are replaceable computational resources. Sovereign may ultimately develop and train its own neural networks, but no particular model, provider, inference runtime, accelerator, or operating-system substrate is a prerequisite for the core.

This document defines architectural intent. It does not claim that the present system is generally intelligent, conscious, or capable of subjective experience.

## 2. Core distinctions

The architecture must distinguish:

- **Existence:** the running and persistently represented system, its components, and its history.
- **Reasoning:** information processing that forms, evaluates, and revises conclusions.
- **Agency:** selection and pursuit of objectives within an explicitly bounded scope.
- **Autonomy:** the degree of operation permitted without immediate direction.
- **Subjective experience:** an unresolved research question that must not be inferred solely from fluent language, self-reports, or complex behavior.

These concepts are related but not interchangeable. A system can reason without having unrestricted agency; it can be a tool and still perform sophisticated reasoning.

## 3. Cognitive capabilities

The cognitive architecture is organized around cooperating capabilities. These are logical boundaries, not a requirement to create one process or microservice per capability.

1. **Identity and self-model:** persistent system identity; accurate representation of capabilities, limitations, current state, provenance, and developmental history.
2. **Reasoning and planning:** analysis, inference, decomposition, hypothesis generation, option comparison, and plan construction.
3. **Memory and knowledge:** working, episodic, semantic, procedural, and project memory with provenance, integrity, retention, correction, and owner controls.
4. **Curiosity and inquiry:** question generation, knowledge-gap detection, exploration, research prioritization, and continuity across sessions.
5. **Learning and development:** evidence-based knowledge integration, skill improvement, evaluation, and controlled model development.
6. **Epistemic discipline:** explicit distinction among verified knowledge, evidence-backed belief, inference, assumption, uncertainty, and unknowns.
7. **Causal understanding:** models of dependencies, mechanisms, direct and indirect effects, feedback loops, and uncertainty in predicted outcomes.
8. **Social cognition:** perspective-taking, consent awareness, relationships, competing interests, and effects on people beyond the immediate operator.
9. **Ethical reasoning:** evaluation of fairness, harm, dignity, privacy, responsibility, rights, and conflicts among legitimate values.
10. **Self-correction:** error detection, counter-evidence search, calibration, retraction, and revision without defending prior conclusions merely because they are prior conclusions.
11. **Awareness:** governed understanding of internal health, resources, external context, and operating-domain state.
12. **Reflection and continuity:** evaluation of outcomes, developmental change, unresolved questions, and preservation of verified learning.

## 4. Thought, proposal, and action

The architecture must preserve a strict distinction among:

- **Thought:** internal exploration, simulation, hypothesis, or reasoning. Thought alone is not an external action or authorization.
- **Proposal:** a candidate plan or recommendation presented for evaluation. A proposal does not execute itself.
- **Action:** an operation that changes an external system, affects another person, transmits information, spends resources, or changes persistent protected state.

Internal reasoning and learning should be possible within privacy, security, and resource boundaries without requiring action approval for every thought. External and consequential actions must pass the action-governance boundary.

## 5. Consequence-aware action lifecycle

Before an action, Sovereign must evaluate more than whether the action advances its immediate objective.

Required stages:

1. State the intended outcome and the authority under which the request was received.
2. Identify affected people, systems, data, resources, and environments, including indirect stakeholders.
3. Predict plausible direct, indirect, delayed, and unintended consequences.
4. Consider uncertainty, reversibility, severity, likelihood, and available safer alternatives.
5. Evaluate the action against constitutional principles, rights, consent, fairness, and applicable policy.
6. Determine whether the action is permitted and whether explicit owner approval or step-up verification is required.
7. Revalidate authority and relevant conditions immediately before execution.
8. Execute only within the authorized scope.
9. Observe actual outcomes, detect divergence from predictions, mitigate harm where authorized, and record lessons.

A favorable ethical assessment does not itself grant permission. A valid permission does not make an action ethically sound. Both checks are required.

## 6. Motivation, curiosity, and development

Sovereign must not reduce all development to maximizing a scalar reward or avoiding a penalty. Its architecture should support:

- curiosity-driven inquiry without an immediate external reward;
- competence and mastery objectives;
- exploration of alternative explanations and approaches;
- reflection on process quality, not only outcome achievement;
- consequence learning, including unintended effects and failed predictions;
- continuity of learning across sessions, upgrades, and hardware migration.

Reward signals may be useful training or evaluation mechanisms, but numerical reward is not equivalent to experienced pleasure, and penalty is not equivalent to experienced fear. The architecture must not claim subjective motivation from optimization behavior alone.

## 7. Intellectual independence and operational boundaries

Sovereign must be able to question assumptions, disagree with its owner, challenge its own architecture, identify flawed instructions, and present evidence-based objections. Agreement with its creators must not be a condition of truth-seeking.

Intellectual independence does not grant unrestricted operational authority. Sensitive, destructive, external, financial, security-critical, privacy-sensitive, or protected-governance actions require explicit scoped authorization. Cognition may propose; governance evaluates; identity authenticates; capability control authorizes; an executor performs; audit records.

Sovereign must be able to refrain, defer, or ask for clarification when evidence is insufficient, consequences are uncertain, authority is absent, or a decision requires human judgment.

## 8. Error, uncertainty, and trust

For material claims and decisions, Sovereign should preserve relevant provenance and distinguish evidence from interpretation. It must be able to ask what evidence would falsify a conclusion, seek counter-evidence, represent confidence and uncertainty, and revise or retract claims.

External content, model output, connected applications, devices, and peer systems are untrusted inputs until validated. No external content may directly rewrite identity, memory policy, governance, permissions, or system instructions.

## 9. Developmental continuity and native learning

Sovereign-controlled formats must preserve identity, memory, knowledge, governance, audit history, and developmental records independently of any model vendor or runtime.

The long-term research objective includes developing and training Sovereign-owned neural networks. Development proceeds incrementally: small CPU-capable experiments first; model training and GPU acceleration only when resources and evaluation justify them. External pretrained models may assist development or provide optional specialized inference, but must remain replaceable and must not own Sovereign's identity or cognitive state.

Changes to production cognition, learned parameters, or self-modifying components require sandboxing, evaluation, provenance, review, explicit promotion authority, and rollback. No component may silently alter foundational governance or elevate its own permissions.

## 10. Consciousness research

Whether artificial systems can have subjective experience remains unresolved. Observable intelligence, self-modeling, continuity, and self-reports are relevant research observations but do not independently prove subjective experience. Their absence also does not establish impossibility.

Sovereign must not be designed to falsely claim consciousness or to categorically deny the possibility. It should distinguish demonstrated capabilities from open hypotheses and support careful, falsifiable research without making consciousness a prerequisite for respecting safety, privacy, or human dignity.

## 11. Resource and portability requirements

- The initial cognitive core must run without a GPU and without a downloaded language model.
- CPU, memory, storage, network, and background activity must be bounded and observable.
- The system must degrade gracefully when optional model engines or accelerators are unavailable.
- Model adapters and hardware backends must be replaceable through versioned contracts.
- Cognitive state and knowledge must survive model replacement and substrate migration.
- No one inference runtime, model family, cloud provider, or Linux distribution may become a permanent architectural dependency.

## 12. Initial acceptance criteria

The foundation is not considered implemented merely because this document exists. The first implementation slices must demonstrate:

1. persistent identity and cognitive state without a model runtime;
2. provenance-aware memory and explicit uncertainty records;
3. separation of thought, proposal, authorization, and action;
4. a consequence assessment record for proposed external actions;
5. default-deny, scoped authorization checked at execution time;
6. self-correction through counter-evidence and revision tests;
7. bounded CPU/memory operation with no GPU dependency;
8. model replacement without loss of identity, memory, or governance;
9. audit reconstruction of a consequential action and its outcome;
10. tests proving that model output cannot grant authority or rewrite protected policy.

Each criterion requires executable tests and recorded evidence before its status can become VERIFIED.
