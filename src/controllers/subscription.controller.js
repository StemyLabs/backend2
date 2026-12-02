import { prisma } from "../lib/prisma.js";
import { stripe } from "../lib/stripe.js";
import { env } from "../config/env.js";
import { syncRetentionFromSubscriptionUpdate } from "../services/retention.service.js";

const planMeta = {
  basic: { plan: "BASIC", priceId: env.STRIPE_BASIC_PRICE_ID, tier: "BASIC" },
  plus: { plan: "PLUS", priceId: env.STRIPE_PLUS_PRICE_ID, tier: "PLUS" },
  pro: { plan: "PRO", priceId: env.STRIPE_PRO_PRICE_ID, tier: "PRO" },
};
const updatableStatuses = new Set(["ACTIVE", "TRIALING", "PAST_DUE"]);

const sortLatest = [{ updatedAt: "desc" }, { createdAt: "desc" }];

const mapStripeStatus = (status) => {
  if (status === "active") return "ACTIVE";
  if (status === "trialing") return "TRIALING";
  if (status === "past_due") return "PAST_DUE";
  return "CANCELED";
};

const FRONTEND_PATH_ALIASES = {
  "home.html": "/",
  "thank-you.html": "/thank-you",
  "subscription.html": "/subscription",
  "profile.html": "/dashboard",
  "dashboard.html": "/dashboard",
  "login.html": "/login",
  "signup.html": "/signup",
  "studio.html": "/studio",
  "about.html": "/about",
  "console.html": "/console",
  "privacy.html": "/privacy",
  "terms.html": "/terms",
  "verify-email.html": "/verify-email",
  "reset-password.html": "/reset-password",
  "account.html": "/dashboard",
  "mastering.html": "/studio",
};

function frontendOrigin() {
  const url = new URL(env.FRONTEND_URL);
  return `${url.protocol}//${url.host}`;
}

/** Build a clean frontend URL: /thank-you, /dashboard?x=1, etc. */
function buildFrontendUrl(relativePath) {
  const raw = String(relativePath || "").trim();
  const qIndex = raw.indexOf("?");
  const hIndex = raw.indexOf("#");
  let pathPart = raw;
  let query = "";
  let hash = "";
  if (qIndex >= 0) {
    pathPart = raw.slice(0, qIndex);
    const rest = raw.slice(qIndex);
    const hashInRest = rest.indexOf("#");
    if (hashInRest >= 0) {
      query = rest.slice(0, hashInRest);
      hash = rest.slice(hashInRest);
    } else {
      query = rest;
    }
  } else if (hIndex >= 0) {
    pathPart = raw.slice(0, hIndex);
    hash = raw.slice(hIndex);
  }

  pathPart = pathPart.replace(/^\/+/, "");
  let pathname = FRONTEND_PATH_ALIASES[pathPart];
  if (!pathname) {
    if (!pathPart) pathname = "/";
    else if (pathPart.endsWith(".html")) pathname = `/${pathPart.replace(/\.html$/i, "")}`;
    else pathname = pathPart.startsWith("/") ? pathPart : `/${pathPart}`;
  }

  return `${frontendOrigin()}${pathname}${query}${hash}`;
}

async function getLatestSubscription(userId) {
  return prisma.subscription.findFirst({
    where: { userId },
    orderBy: sortLatest,
  });
}

async function ensureStripeCustomerForUser(userId) {
  const latestSub = await getLatestSubscription(userId);
  if (latestSub?.stripeCustomerId) return latestSub.stripeCustomerId;
  const user = await prisma.user.findUnique({ where: { id: userId } });
  const customer = await stripe.customers.create({
    email: user.email,
    metadata: { userId },
  });
  return customer.id;
}

async function createBillingPortalRedirect(customerId, returnUrl) {
  const session = await stripe.billingPortal.sessions.create({
    customer: customerId,
    return_url: returnUrl,
  });
  return session.url;
}

function stripePriceIdError(priceId, envName) {
  if (!priceId || !String(priceId).trim()) {
    return `${envName} is not set. Add a Stripe Price ID (starts with price_) to your server .env.`;
  }
  const id = String(priceId).trim();
  if (id.startsWith("prod_")) {
    return `${envName} is a Product ID (${id.slice(0, 14)}…). Checkout requires a Price ID: Stripe Dashboard → Products → open the product → under Pricing copy the Price ID (price_…), not the Product ID.`;
  }
  if (!id.startsWith("price_")) {
    return `${envName} should be a Stripe recurring Price ID starting with "price_". Current value does not look like a price id.`;
  }
  return null;
}

export const createCheckoutSession = async (req, res) => {
  try {
    const { plan } = req.body;
    const selected = planMeta[String(plan || "").toLowerCase()];
    if (!selected?.priceId) {
      return res.status(400).json({ message: "Invalid plan or price id missing" });
    }
    const planKey = String(plan || "").toLowerCase();
    const envName = planKey === "basic" ? "STRIPE_BASIC_PRICE_ID" : (planKey === "plus" ? "STRIPE_PLUS_PRICE_ID" : "STRIPE_PRO_PRICE_ID");
    const priceFormatErr = stripePriceIdError(selected.priceId, envName);
    if (priceFormatErr) {
      return res.status(400).json({ message: priceFormatErr });
    }
    if (!stripe) {
      return res.status(500).json({ message: "Stripe is not configured" });
    }

    const latestSub = await getLatestSubscription(req.userId);
    if (
      latestSub?.stripeSubscriptionId &&
      latestSub?.stripeCustomerId &&
      updatableStatuses.has(latestSub.status)
    ) {
      const stripeSub = await stripe.subscriptions.retrieve(latestSub.stripeSubscriptionId, {
        expand: ["items.data.price"],
      });
      const currentItem = stripeSub.items?.data?.[0];
      if (!currentItem?.id) {
        return res.status(400).json({ message: "Existing Stripe subscription item not found" });
      }

      const hasSamePrice = currentItem.price?.id === selected.priceId;
      if (hasSamePrice) {
        return res.json({ message: "Subscription is already on this plan", updated: true });
      }

      try {
        // Directly upgrade or switch the subscription in Stripe
        const updatedSub = await stripe.subscriptions.update(latestSub.stripeSubscriptionId, {
          items: [{
            id: currentItem.id,
            price: selected.priceId,
          }],
          proration_behavior: "always_invoice",
          payment_behavior: "pending_if_incomplete",
          metadata: {
            userId: req.userId,
            plan: selected.plan,
            tier: selected.tier || selected.plan,
          },
        });

        const mappedStatus = mapStripeStatus(updatedSub.status);
        const periodEnd = updatedSub.current_period_end
          ? new Date(updatedSub.current_period_end * 1000)
          : latestSub.currentPeriodEnd;

        await prisma.subscription.update({
          where: { id: latestSub.id },
          data: {
            plan: selected.plan,
            status: mappedStatus,
            currentPeriodEnd: periodEnd,
          },
        });

        await prisma.user.update({
          where: { id: req.userId },
          data: { plan: selected.plan },
        });

        await syncRetentionFromSubscriptionUpdate({
          userId: req.userId,
          status: mappedStatus,
          stripeSub: updatedSub,
        });

        // Check if invoice requires customer confirmation / 3DS
        if (updatedSub.latest_invoice) {
          try {
            const invoice = typeof updatedSub.latest_invoice === "string"
              ? await stripe.invoices.retrieve(updatedSub.latest_invoice)
              : updatedSub.latest_invoice;
            if (invoice?.hosted_invoice_url && (invoice.status === "open" || invoice.status === "uncollectible")) {
              return res.json({
                message: "Payment confirmation required for upgrade",
                url: invoice.hosted_invoice_url,
                updated: true,
                plan: selected.plan,
                tier: selected.tier || "PLUS",
              });
            }
          } catch (invErr) {
            console.warn("[Upgrade Invoice] Check warning:", invErr.message);
          }
        }

        return res.json({
          message: `Plan upgraded to ${selected.tier === "PLUS" ? "Plus" : selected.tier || "Plus"} successfully!`,
          updated: true,
          plan: selected.plan,
          tier: selected.tier || "PLUS",
        });
      } catch (updateErr) {
        console.warn("[Stripe Sub Update] Direct update error, falling back to portal or checkout:", updateErr.message);
        // If direct subscription update is not supported for this customer state, open billing portal with plan change
        const portalUrl = await createBillingPortalRedirect(
          latestSub.stripeCustomerId,
          buildFrontendUrl("profile.html?portal=return&intent=plan-change")
        );
        return res.json({
          message: "Redirecting to Stripe to confirm plan change",
          url: portalUrl,
        });
      }
    }

    const customerId = await ensureStripeCustomerForUser(req.userId);
    const successUrl = buildFrontendUrl("thank-you.html");
    const cancelUrl = buildFrontendUrl("subscription.html?checkout=cancel");
    const session = await stripe.checkout.sessions.create({
      mode: "subscription",
      customer: customerId,
      line_items: [{ price: selected.priceId, quantity: 1 }],
      subscription_data: {
        metadata: {
          userId: req.userId,
          plan: selected.plan,
          tier: selected.tier || selected.plan,
        },
      },
      allow_promotion_codes: true,
      adaptive_pricing: { enabled: true },
      locale: "auto",
      payment_method_collection: "if_required",
      success_url: successUrl,
      cancel_url: cancelUrl,
    });

    return res.json({ url: session.url });
  } catch (error) {
    console.error("Checkout error:", error);
    return res.status(500).json({ message: "Failed to create checkout session" });
  }
};

export const createPortalSession = async (req, res) => {
  try {
    if (!stripe) {
      return res.status(500).json({ message: "Stripe is not configured" });
    }
    const intent = String(req.body?.intent || "manage").toLowerCase();
    const latest = await prisma.subscription.findFirst({
      where: { userId: req.userId, stripeCustomerId: { not: null } },
      orderBy: sortLatest,
    });
    if (!latest?.stripeCustomerId) {
      return res.status(404).json({ message: "No Stripe customer found" });
    }

    let url = null;
    if (intent === "cancel" && latest?.stripeSubscriptionId) {
      const session = await stripe.billingPortal.sessions.create({
        customer: latest.stripeCustomerId,
        return_url: buildFrontendUrl("profile.html?portal=return&intent=cancel"),
        flow_data: {
          type: "subscription_cancel",
          subscription_cancel: {
            subscription: latest.stripeSubscriptionId,
          },
          after_completion: {
            type: "redirect",
            redirect: {
              return_url: buildFrontendUrl("profile.html?portal=return&intent=cancel"),
            },
          },
        },
      });
      url = session.url;
    } else {
      url = await createBillingPortalRedirect(
        latest.stripeCustomerId,
        buildFrontendUrl("profile.html?portal=return")
      );
    }
    return res.json({ url });
  } catch (error) {
    console.error("Portal error:", error);
    return res.status(500).json({ message: "Failed to create portal session" });
  }
};

export const getCurrentSubscription = async (req, res) => {
  let current = await getLatestSubscription(req.userId);

  // Compute masters used in current billing period
  let mastersUsed = 0;
  try {
    let periodStart = new Date();
    if (current?.currentPeriodEnd) {
      periodStart = new Date(current.currentPeriodEnd);
      periodStart.setMonth(periodStart.getMonth() - 1);
    } else {
      periodStart.setDate(periodStart.getDate() - 30);
    }
    mastersUsed = await prisma.master.count({
      where: {
        userId: req.userId,
        status: "COMPLETE",
        createdAt: { gte: periodStart },
      },
    });
  } catch (countErr) {
    console.warn("[SUBSCRIPTION] mastersUsed count error:", countErr.message);
  }

  if (!current?.stripeCustomerId || !stripe) {
    const periodEnd = current?.currentPeriodEnd || null;
    return res.json({
      subscription: current
        ? {
            ...current,
            nextBillingDate: periodEnd ? periodEnd.toISOString() : null,
            mastersUsed,
          }
        : null,
      invoices: [],
    });
  }

  if (current?.stripeSubscriptionId) {
    try {
      const stripeSub = await stripe.subscriptions.retrieve(current.stripeSubscriptionId);
      const periodEnd = stripeSub.current_period_end
        ? new Date(stripeSub.current_period_end * 1000)
        : current.currentPeriodEnd;
      const patchData = {
        status: mapStripeStatus(stripeSub.status),
        currentPeriodEnd: periodEnd,
        trialEndsAt: stripeSub.trial_end ? new Date(stripeSub.trial_end * 1000) : null,
        cancelAtPeriodEnd: Boolean(stripeSub.cancel_at_period_end),
      };
      await prisma.subscription.update({
        where: { id: current.id },
        data: patchData,
      });
      await syncRetentionFromSubscriptionUpdate({
        userId: req.userId,
        status: patchData.status,
        stripeSub,
      });
      current = {
        ...current,
        ...patchData,
        currentPeriodEnd: periodEnd,
        nextBillingDate: periodEnd ? periodEnd.toISOString() : null,
        cancelAtPeriodEnd: Boolean(stripeSub.cancel_at_period_end),
        canceledAt: stripeSub.canceled_at ? new Date(stripeSub.canceled_at * 1000) : null,
      };
    } catch (err) {
      // Keep response working even if Stripe retrieve has a transient issue.
      const periodEnd = current.currentPeriodEnd || null;
      current = {
        ...current,
        nextBillingDate: periodEnd ? periodEnd.toISOString() : null,
        cancelAtPeriodEnd: false,
        canceledAt: null,
      };
    }
  } else {
    const periodEnd = current?.currentPeriodEnd || null;
    current = {
      ...current,
      nextBillingDate: periodEnd ? periodEnd.toISOString() : null,
      cancelAtPeriodEnd: false,
      canceledAt: null,
    };
  }

  const invoices = await stripe.invoices.list({
    customer: current.stripeCustomerId,
    limit: 10,
  });

  const formattedInvoices = invoices.data.map((invoice) => ({
    id: invoice.id,
    hostedInvoiceUrl: invoice.hosted_invoice_url,
    invoicePdf: invoice.invoice_pdf,
    status: invoice.status,
    amountPaid: invoice.amount_paid,
    amountDue: invoice.amount_due,
    currency: invoice.currency,
    created: invoice.created,
    periodStart: invoice.period_start,
    periodEnd: invoice.period_end,
  }));

  if (current) {
    current.mastersUsed = mastersUsed;
  }

  return res.json({ subscription: current, invoices: formattedInvoices });
};
